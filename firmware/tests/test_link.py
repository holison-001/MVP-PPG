"""실제 포트를 열지 않는 PC 기동 도구 시험."""

import contextlib
import importlib.util
import io
from pathlib import Path
import struct
import sys
import tempfile
import unittest

MODULE_PATH = Path(__file__).resolve().parents[1] / "tools" / "ppg_link.py"
SPEC = importlib.util.spec_from_file_location("ppg_link", MODULE_PATH)
ppg = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = ppg
SPEC.loader.exec_module(ppg)


def control(kind, ident, opcode, payload=b"", result=0, tick=0):
    return ppg.encode_frame(struct.pack("<BHIBBB", kind, ident, tick, len(payload), opcode, result) + payload)


def data(seq, count=32, overflow=0, flags=0):
    return ppg.encode_frame(struct.pack("<BHIBBB", ppg.DATA, seq, 123, count, overflow, flags)
                            + bytes((n % 256 for n in range(count * 3))))


def info():
    return struct.pack("<6BHII16s", 1, 0, 7, 32, 48, 0, 0, 250000, 1, b"test")


def status(session=0):
    payload = bytearray(48)
    struct.pack_into("<I", payload, 8, session)
    struct.pack_into("<H", payload, 44, 65535)
    return bytes(payload)


def stopped(session=0):
    return struct.pack("<IHHIIII", session, 65535, 1, 0, 0, 0, 0)


class FakeClock:
    def __init__(self):
        self.now = 0.0

    def __call__(self):
        return self.now

    def sleep(self, amount):
        self.now += amount


class FakeSerial:
    def __init__(self, clock, on_write):
        self.clock = clock
        self.on_write = on_write
        self.writes = []
        self.times = []
        self.rx = bytearray()

    def write(self, wire):
        self.writes.append(bytes(wire))
        self.times.append(self.clock())
        self.rx.extend(self.on_write(ppg.decode_frame(wire[:-1]), len(self.writes)))
        return len(wire)

    def read(self, size):
        self.clock.sleep(0.025)
        count = min(len(self.rx), size, 7)
        result = bytes(self.rx[:count])
        del self.rx[:count]
        return result


class CodecTests(unittest.TestCase):
    def test_known_crc_and_cobs(self):
        self.assertEqual(ppg.crc16(b"123456789"), 0x29B1)
        self.assertEqual(ppg.crc16(b""), 0xFFFF)
        self.assertEqual(ppg.encode_frame(b""), b"\x03\xff\xff\0")
        self.assertEqual(ppg.encode_frame(b"\0"), b"\x01\x03\xf0\xe1\0")

    def test_maximum_data_and_control(self):
        wire = data(65535)
        self.assertEqual(len(wire), 110)
        parsed = ppg.decode_frame(wire[:-1])
        self.assertEqual(parsed.transaction_id, 65535)
        self.assertEqual(parsed.count, 32)
        self.assertEqual(len(parsed.payload), 96)
        wire = control(ppg.RESPONSE, 1, 3, status())
        self.assertEqual(len(wire), 62)
        self.assertEqual(len(ppg.decode_frame(wire[:-1]).payload), 48)

    def test_fragmented_stream_and_resynchronization(self):
        decoder = ppg.StreamDecoder()
        valid = data(1, 1)
        stream = b"\0" + b"\xffbroken\0" + b"\x01" * 120 + b"\0" + valid
        frames = []
        for byte in stream:
            frames.extend(decoder.feed(bytes([byte])))
        self.assertEqual(decoder.errors, 2)
        self.assertEqual(len(frames), 1)
        self.assertEqual(frames[0].transaction_id, 1)
        decoder.feed(valid[:-1])
        decoder.finish()
        self.assertEqual(decoder.truncated, 1)
        self.assertEqual(decoder.errors, 3)

    def test_every_single_bit_change_and_truncation_rejected(self):
        wire = ppg.encode_request(123, 1, b"\0\x01\0\xff")[:-1]
        for position in range(len(wire)):
            with self.assertRaises(ppg.ProtocolError):
                ppg.decode_frame(wire[:position])
            for bit in range(8):
                corrupted = bytearray(wire)
                corrupted[position] ^= 1 << bit
                with self.assertRaises(ppg.ProtocolError):
                    ppg.decode_frame(bytes(corrupted))

    def test_fixed_lengths_and_reserved_values(self):
        invalid = [control(ppg.RESPONSE, 1, 3, bytes(47)),
                   control(ppg.RESPONSE, 0, 1, bytes(4)),
                   control(ppg.RESPONSE, 1, 1, bytes(4), result=4),
                   control(ppg.REQUEST, 1, 2, tick=1),
                   control(ppg.EVENT, 1, 1, bytes(8)),
                   control(ppg.EVENT, 0, 1, b"\x01\x01" + bytes(6)),
                   control(0x23, 1, 1, bytes(4))]
        malformed_status = bytearray(status())
        malformed_status[43] = 1
        invalid.append(control(ppg.RESPONSE, 1, 3, malformed_status))
        for wire in invalid:
            with self.subTest(wire=wire), self.assertRaises(ppg.ProtocolError):
                ppg.decode_frame(wire[:-1])

    def test_config_adc_and_inactive_led_currents(self):
        config = bytearray([1, 2, 1, 5, 0, 0, 3, 1, 0, 0, 0, 0])
        payload = struct.pack("<I", 1) + config
        self.assertEqual(ppg.decode_config(payload)["ADC 범위 코드"], 3)
        config[6] = 4
        with self.assertRaises(ppg.ProtocolError):
            ppg.decode_config(struct.pack("<I", 1) + config)
        config[6], config[4] = 3, 1
        with self.assertRaises(ppg.ProtocolError):
            ppg.decode_config(struct.pack("<I", 1) + config)
        config[4], config[5] = 0, 1
        with self.assertRaises(ppg.ProtocolError):
            ppg.decode_config(struct.pack("<I", 1) + config)

    def test_sequence_wrap_gap_duplicate_and_restart(self):
        observer = ppg.Observer()
        for seq in (65535, 0, 2, 2):
            observer.observe(ppg.decode_frame(data(seq, 1)[:-1]))
        self.assertEqual(observer.sequence_missing, 1)
        self.assertEqual(observer.sequence_reordered, 1)
        restart = control(ppg.EVENT, 0, 2, struct.pack("<IIB3x", 5, 1, 6))
        observer.observe(ppg.decode_frame(restart[:-1]))
        self.assertEqual(observer.session_id, 5)
        self.assertEqual(observer.epoch, 1)
        self.assertEqual(observer.restarts, 1)

    def test_started_boundary_and_replayed_response(self):
        observer = ppg.Observer()
        started = control(ppg.RESPONSE, 1, 0x20, struct.pack("<IIBBH", 5, 1, 0, 0, 0))
        observer.observe(ppg.decode_frame(started[:-1]))
        observer.observe(ppg.decode_frame(data(2, 1)[:-1]))
        self.assertEqual(observer.sequence_missing, 2)
        observer.observe(ppg.decode_frame(started[:-1]))
        observer.observe(ppg.decode_frame(data(3, 1)[:-1]))
        self.assertEqual(observer.sequence_missing, 2)


class LinkTests(unittest.TestCase):
    def make_link(self, on_write, start_id=1):
        clock = FakeClock()
        serial = FakeSerial(clock, on_write)
        link = ppg.Link(serial, start_id=start_id, clock=clock, sleep=clock.sleep)
        return link, serial

    def test_retry_reuses_frame_and_id(self):
        def reply(request, count):
            return b"" if count < 3 else control(ppg.RESPONSE, request.transaction_id, request.code, request.payload)
        link, serial = self.make_link(reply, 65535)
        response = link.request(1, b"test")
        self.assertEqual(response.payload, b"test")
        self.assertEqual(len(serial.writes), 3)
        self.assertEqual(len(set(serial.writes)), 1)
        self.assertEqual(link.next_id, 1)
        self.assertTrue(all(b - a >= 0.2 for a, b in zip(serial.times, serial.times[1:])))

    def test_all_retries_timeout_and_release_pending(self):
        link, serial = self.make_link(lambda request, count: b"")
        with self.assertRaises(ppg.LinkError):
            link.request(3)
        self.assertEqual(len(serial.writes), 3)
        self.assertFalse(link.pending)

    def test_interleaved_data_events_and_wrong_response(self):
        def reply(request, count):
            boot = control(ppg.EVENT, 0, 1, struct.pack("<B3xI", 1, 0))
            wrong_id = control(ppg.RESPONSE, 99, 1, bytes(4))
            wrong_opcode = control(ppg.RESPONSE, request.transaction_id, 2, info())
            answer = control(ppg.RESPONSE, request.transaction_id, 1, request.payload)
            return boot + data(0, 1) + wrong_id + wrong_opcode + answer
        link, _ = self.make_link(reply)
        link.request(1, b"test")
        self.assertEqual(link.observer.boots, 1)
        self.assertEqual(link.observer.data_packets, 1)
        self.assertEqual(link.unmatched_responses, 2)

    def test_device_error_is_not_retried(self):
        link, serial = self.make_link(lambda req, _: control(ppg.RESPONSE, req.transaction_id, req.code, result=4))
        with self.assertRaises(ppg.DeviceError) as caught:
            link.request(3)
        self.assertEqual(caught.exception.result, 4)
        self.assertEqual(len(serial.writes), 1)

    def test_stop_uses_status_session_and_rate_limit(self):
        def reply(request, count):
            if request.code == 3:
                return control(ppg.RESPONSE, request.transaction_id, 3, status(23))
            self.assertEqual(request.code, 0x21)
            self.assertEqual(struct.unpack("<I", request.payload)[0], 23)
            return control(ppg.RESPONSE, request.transaction_id, 0x21, stopped(23))
        link, serial = self.make_link(reply)
        self.assertEqual(ppg.decode_stop(link.stop().payload)["세션"], 23)
        self.assertGreaterEqual(serial.times[1] - serial.times[0], 0.2)
        self.assertTrue(link.observer.stop_confirmed)

    def test_boot_during_stop_is_not_retried(self):
        def reply(request, count):
            if request.code == 3:
                return control(ppg.RESPONSE, request.transaction_id, 3, status(2))
            return control(ppg.EVENT, 0, 1, struct.pack("<B3xI", 1, 0))
        link, serial = self.make_link(reply)
        with self.assertRaises(ppg.LinkError):
            link.stop()
        self.assertEqual(len(serial.writes), 2)
        self.assertFalse(link.observer.stop_confirmed)

    def test_nested_request_rejected(self):
        link, _ = self.make_link(lambda request, count: b"")
        link.pending = True
        with self.assertRaises(ppg.LinkError):
            link.request(3)


class FileAndCliTests(unittest.TestCase):
    def test_validate_does_not_change_input(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "rx.bin"
            original = data(65535, 1) + data(0, 1) + control(ppg.RESPONSE, 1, 0x21, stopped())
            path.write_bytes(original)
            result, code = ppg.validate_file(path)
            self.assertEqual(code, 4)
            self.assertTrue(result["세션 경계 미확정"])
            self.assertEqual(result["시작 경계 불명 구간"], 1)
            self.assertEqual(result["DATA 패킷"], 2)
            self.assertEqual(result["유효 프레임"], 3)
            self.assertEqual(path.read_bytes(), original)
            self.assertEqual(list(Path(folder).iterdir()), [path])

    def test_validate_session_boundaries_and_error_priority(self):
        started = control(ppg.RESPONSE, 1, 0x20, struct.pack("<IIBBH", 5, 1, 0, 0, 0))
        stop_payload = struct.pack("<IHHIIII", 5, 0, 0, 1, 0, 0, 0)
        stop = control(ppg.RESPONSE, 2, 0x21, stop_payload)
        boot = control(ppg.EVENT, 0, 1, struct.pack("<B3xI", 1, 0))
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "rx.bin"
            # STARTED가 있어도 STOPPED를 못 받으면 정상 완료가 아니다.
            path.write_bytes(started + data(0, 1))
            result, code = ppg.validate_file(path)
            self.assertEqual(code, 4)
            self.assertTrue(result["끝에서 정지 미확인"])
            # 시작 없이 DATA만 있는 부분 파일도 경계 불명으로 구분한다.
            path.write_bytes(data(0, 1))
            result, code = ppg.validate_file(path)
            self.assertEqual(code, 4)
            self.assertEqual(result["시작 경계 불명 구간"], 1)
            # 시작·데이터·정지의 순서가 모두 확인되면 정상이다.
            path.write_bytes(started + data(0, 1) + stop)
            result, code = ppg.validate_file(path)
            self.assertEqual(code, 0)
            self.assertFalse(result["세션 경계 미확정"])
            self.assertTrue(result["전체 측정 경계 확인"])
            self.assertEqual(result["시작과 정지가 확인된 세션"], 1)
            # BOOT 뒤의 STOP 0이 앞서 끊긴 세션을 확정하지 않는다.
            path.write_bytes(started + data(0, 1) + boot + control(ppg.RESPONSE, 3, 0x21, stopped()))
            result, code = ppg.validate_file(path)
            self.assertEqual(code, 4)
            self.assertTrue(result["정지 확인"])
            self.assertTrue(result["세션 경계 미확정"])
            self.assertEqual(result["정지 미확인 채 끊긴 구간"], 1)
            # 재부팅 뒤의 새 완전한 세션도 과거 미확인을 지우지 않는다.
            path.write_bytes(started + data(0, 1) + boot + started + data(0, 1) + stop)
            result, code = ppg.validate_file(path)
            self.assertEqual(code, 4)
            self.assertEqual(result["시작과 정지가 확인된 세션"], 1)
            # CRC·손실 오류가 함께 있으면 코드 3을 우선한다.
            path.write_bytes(started + data(0, 1) + b"broken\0")
            result, code = ppg.validate_file(path)
            self.assertEqual(code, 3)
            self.assertTrue(result["세션 경계 미확정"])

    def test_validate_gap_corruption_direction_and_empty(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "rx.bin"
            path.write_bytes(data(0, 1) + data(2, 1) + b"garbage\0" + ppg.encode_request(1, 3))
            result, code = ppg.validate_file(path)
            self.assertEqual(code, 3)
            self.assertEqual(result["순번 누락"], 1)
            self.assertEqual(result["프레임 오류"], 1)
            self.assertEqual(result["수신 방향 오류"], 1)
            path.write_bytes(b"")
            self.assertEqual(ppg.validate_file(path)[1], 2)

    def test_validate_rejects_data_after_stopped_and_reported_loss(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "rx.bin"
            path.write_bytes(control(ppg.RESPONSE, 1, 0x21, stopped()) + data(0, 1))
            result, code = ppg.validate_file(path)
            self.assertEqual(code, 3)
            self.assertEqual(result["STOPPED 이후 DATA"], 1)
            summary = struct.pack("<IHHIIII", 1, 1, 0, 2, 4, 6, 0)
            path.write_bytes(control(ppg.RESPONSE, 1, 0x21, summary))
            result, code = ppg.validate_file(path)
            self.assertEqual(code, 3)
            self.assertEqual(result["종료 요약의 송신 폐기 항목"], 6)

    def test_help_and_argument_errors_are_korean(self):
        self.assertIn("사용법:", ppg.build_parser().format_help())
        with contextlib.redirect_stderr(io.StringIO()) as output:
            self.assertEqual(ppg.main(["status"]), 2)
        self.assertIn("명령 인수", output.getvalue())


if __name__ == "__main__":
    unittest.main()
