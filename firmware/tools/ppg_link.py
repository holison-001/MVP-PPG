"""최초 보드 기동용 UART 조회·정지 도구. 측정 시작·기록·GUI는 미구현이다."""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import json
from pathlib import Path
import secrets
import struct
import sys
import time

DATA, REQUEST, RESPONSE, EVENT = 0x11, 0x12, 0x13, 0x14
REQUEST_LENGTHS = {0x01: 4, 0x02: 0, 0x03: 0, 0x04: 0,
                   0x10: 12, 0x20: 4, 0x21: 4, 0x30: 0}
RESPONSE_LENGTHS = {0x01: 4, 0x02: 32, 0x03: 48, 0x04: 16,
                    0x10: 16, 0x20: 12, 0x21: 24, 0x30: 0}
RESULT_NAMES = {1: "미지원 명령", 2: "잘못된 길이", 3: "허용되지 않는 값",
                4: "처리 중", 5: "준비되지 않음", 6: "I²C 오류", 7: "송신 큐 부족",
                8: "요청 ID 충돌", 9: "세션 불일치", 10: "설정 ID 불일치",
                11: "내부 오류", 12: "처리 시간 초과"}
STATE_NAMES = ["IDLE", "CONFIGURING", "STARTING", "STREAMING",
               "STOPPING", "RECOVERING", "ERROR"]


class ProtocolError(ValueError):
    pass


class LinkError(RuntimeError):
    pass


class DeviceError(LinkError):
    def __init__(self, result: int):
        self.result = result
        super().__init__(f"장치 거절: {RESULT_NAMES.get(result, '알 수 없는 결과')} (0x{result:02X})")


def crc16(data: bytes) -> int:
    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ (0x1021 if crc & 0x8000 else 0)) & 0xFFFF
    return crc


def encode_frame(body: bytes) -> bytes:
    if len(body) > 106:
        raise ProtocolError("프레임 본문이 너무 깁니다.")
    source = body + struct.pack("<H", crc16(body))
    encoded = bytearray([0])
    code_at, code = 0, 1
    for byte in source:
        if byte:
            encoded.append(byte)
            code += 1
        else:
            encoded[code_at] = code
            code_at, code = len(encoded), 1
            encoded.append(0)
    encoded[code_at] = code
    encoded.append(0)
    return bytes(encoded)


@dataclass(frozen=True)
class Frame:
    kind: int
    transaction_id: int
    uptime_ms: int
    code: int
    result: int
    payload: bytes
    count: int = 0
    overflow: int = 0
    flags: int = 0


def decode_frame(encoded: bytes) -> Frame:
    """종료 바이트를 제외한 COBS 프레임을 검증한다."""
    if not 13 <= len(encoded) <= 109 or 0 in encoded:
        raise ProtocolError("COBS 프레임 길이 또는 구분 바이트 오류")
    decoded = bytearray()
    index = 0
    while index < len(encoded):
        code = encoded[index]
        index += 1
        end = index + code - 1
        if end > len(encoded):
            raise ProtocolError("COBS 블록이 잘렸습니다.")
        decoded.extend(encoded[index:end])
        index = end
        if code != 255 and index < len(encoded):
            decoded.append(0)
    if len(decoded) < 12 or crc16(decoded[:-2]) != struct.unpack_from("<H", decoded, len(decoded) - 2)[0]:
        raise ProtocolError("CRC 오류 또는 잘린 헤더")
    kind, ident, uptime, length, code, result = struct.unpack_from("<BHIBBB", decoded)
    payload = bytes(decoded[10:-2])
    if kind == DATA:
        if not 1 <= length <= 32 or len(payload) != length * 3 or code > 127 or result & 0xF0:
            raise ProtocolError("DATA 길이 또는 예약 비트 오류")
        return Frame(kind, ident, uptime, 0, 0, payload, length, code, result)
    if kind not in (REQUEST, RESPONSE, EVENT) or length > 48 or length != len(payload):
        raise ProtocolError("지원되지 않는 프레임 종류 또는 제어 길이")
    if kind == REQUEST:
        if not ident or uptime or result or code not in REQUEST_LENGTHS or length != REQUEST_LENGTHS[code]:
            raise ProtocolError("요청 헤더 또는 명령 길이 오류")
    elif kind == RESPONSE:
        if not ident or result > 12 or (result and length):
            raise ProtocolError("응답 ID 또는 결과 길이 오류")
        if not result and (code not in RESPONSE_LENGTHS or length != RESPONSE_LENGTHS[code]):
            raise ProtocolError("성공 응답의 명령별 길이 오류")
        if not result:
            validators = {2: decode_info, 3: decode_status, 4: decode_config,
                          0x10: decode_config, 0x21: decode_stop}
            if code in validators:
                validators[code](payload)
            elif code == 0x20:
                session, config_id, profile, flags, first_seq = struct.unpack("<IIBBH", payload)
                if not session or not config_id or profile > 2 or flags or first_seq:
                    raise ProtocolError("STARTED 필드 또는 예약값 오류")
    else:
        if ident or result or code not in (1, 2, 3) or length != (8 if code == 1 else 12):
            raise ProtocolError("이벤트 헤더 또는 길이 오류")
        reserved = payload[1:4] if code == 1 else payload[9:12]
        if reserved != b"\0\0\0" or (code == 1 and payload[0] > 4):
            raise ProtocolError("이벤트 예약 바이트 오류")
    return Frame(kind, ident, uptime, code, result, payload)


def encode_request(ident: int, opcode: int, payload: bytes = b"") -> bytes:
    if not 1 <= ident <= 65535 or opcode not in REQUEST_LENGTHS or len(payload) != REQUEST_LENGTHS[opcode]:
        raise ProtocolError("요청 ID 또는 명령별 길이가 올바르지 않습니다.")
    return encode_frame(struct.pack("<BHIBBB", REQUEST, ident, 0, len(payload), opcode, 0) + payload)


class StreamDecoder:
    def __init__(self):
        self.buffer = bytearray()
        self.dropping = False
        self.errors = 0
        self.truncated = 0

    def feed(self, data: bytes) -> list[Frame]:
        frames = []
        for byte in data:
            if byte == 0:
                if self.dropping:
                    self.dropping = False
                elif self.buffer:
                    try:
                        frames.append(decode_frame(bytes(self.buffer)))
                    except ProtocolError:
                        self.errors += 1
                self.buffer.clear()
            elif not self.dropping:
                if len(self.buffer) == 109:
                    self.errors += 1
                    self.buffer.clear()
                    self.dropping = True
                else:
                    self.buffer.append(byte)
        return frames

    def finish(self):
        if self.buffer or self.dropping:
            self.truncated += 1
            if not self.dropping:
                self.errors += 1
            self.buffer.clear()
            self.dropping = False


class Observer:
    def __init__(self):
        self.data_packets = self.fifo_items = self.sequence_missing = 0
        self.sequence_reordered = self.events = self.boots = self.restarts = self.fatals = 0
        self.sensor_lost_min = self.data_error_flags = self.direction_errors = 0
        self.last_seq = None
        self.started_session = None
        self.measurement_session = None
        self.open_segment = False
        self.stream_observed = False
        self.unknown_start_segments = 0
        self.unconfirmed_closed_segments = 0
        self.confirmed_sessions = 0
        self.data_after_stop = 0
        self.stopped_sensor_lost_min = self.stopped_tx_dropped_items = 0
        self.state = self.session_id = self.epoch = None
        self.stop_confirmed = False

    def observe(self, frame: Frame):
        if frame.kind == DATA:
            if self.stop_confirmed:
                self.data_after_stop += 1
            elif not self.open_segment:
                self.open_segment = True
                self.measurement_session = None
                self.unknown_start_segments += 1
            self.stream_observed = True
            self.data_packets += 1
            self.fifo_items += frame.count
            self.sensor_lost_min += frame.overflow
            self.data_error_flags |= frame.flags
            if self.last_seq is not None:
                gap = (frame.transaction_id - self.last_seq - 1) & 65535
                if gap >= 32768:
                    self.sequence_reordered += 1
                    return
                self.sequence_missing += gap
            self.last_seq = frame.transaction_id
        elif frame.kind == EVENT:
            self.events += 1
            if frame.code == 1:
                if self.open_segment:
                    self.unconfirmed_closed_segments += 1
                self.open_segment = False
                self.measurement_session = None
                self.boots += 1
                self.last_seq = None
                self.state, self.session_id, self.epoch = 0, 0, 0
                self.started_session = None
                self.stop_confirmed = False
            else:
                self.session_id, self.epoch = struct.unpack_from("<II", frame.payload)
                if frame.code == 2:
                    self.restarts += 1
                else:
                    self.fatals += 1
        elif frame.kind == REQUEST:
            self.direction_errors += 1
        elif not frame.result:
            if frame.code == 3:
                self.state = frame.payload[0]
                self.epoch, self.session_id = struct.unpack_from("<II", frame.payload, 4)
            elif frame.code == 0x20:
                self.session_id = struct.unpack_from("<I", frame.payload)[0]
                if self.started_session != self.session_id:
                    if self.open_segment:
                        self.unconfirmed_closed_segments += 1
                    self.started_session = self.session_id
                    self.measurement_session = self.session_id
                    self.open_segment = True
                    self.stream_observed = True
                    first_seq = struct.unpack_from("<H", frame.payload, 10)[0]
                    self.epoch, self.last_seq = 0, (first_seq - 1) & 65535
                    self.stop_confirmed = False
            elif frame.code == 0x21:
                self.session_id = struct.unpack_from("<I", frame.payload)[0]
                self.stopped_sensor_lost_min, self.stopped_tx_dropped_items = struct.unpack_from("<II", frame.payload, 12)
                if self.open_segment and self.measurement_session not in (None, self.session_id):
                    self.stop_confirmed = False
                else:
                    if self.open_segment and self.measurement_session is not None:
                        self.confirmed_sessions += 1
                    self.open_segment = False
                    self.stop_confirmed = True

    def boundary_unconfirmed(self) -> bool:
        return bool(self.open_segment or self.unknown_start_segments or self.unconfirmed_closed_segments)

    def summary(self) -> dict:
        return {"DATA 패킷": self.data_packets, "FIFO 항목": self.fifo_items,
                "순번 누락": self.sequence_missing, "중복·역순": self.sequence_reordered,
                "이벤트": self.events, "BOOT": self.boots, "센서 재시작": self.restarts,
                "FATAL": self.fatals, "센서 손실 하한": self.sensor_lost_min,
                "DATA 오류 플래그": self.data_error_flags, "수신 방향 오류": self.direction_errors,
                "STOPPED 이후 DATA": self.data_after_stop,
                "종료 요약의 센서 손실 하한": self.stopped_sensor_lost_min,
                "종료 요약의 송신 폐기 항목": self.stopped_tx_dropped_items,
                "상태": self.state, "세션": self.session_id, "epoch": self.epoch,
                "정지 확인": self.stop_confirmed,
                "세션 경계 미확정": self.boundary_unconfirmed(),
                "시작 경계 불명 구간": self.unknown_start_segments,
                "정지 미확인 채 끊긴 구간": self.unconfirmed_closed_segments,
                "끝에서 정지 미확인": self.open_segment,
                "시작과 정지가 확인된 세션": self.confirmed_sessions,
                "전체 측정 경계 확인": self.stream_observed and not self.boundary_unconfirmed()}


class Link:
    """포트를 소유한 호출자가 닫는다. request는 하나씩 호출한다."""
    def __init__(self, serial_port, *, start_id=None, clock=time.monotonic, sleep=time.sleep):
        self.port = serial_port
        self.next_id = start_id if start_id is not None else secrets.randbelow(65535) + 1
        if not 1 <= self.next_id <= 65535:
            raise ValueError("요청 ID는 1부터 65535까지입니다.")
        self.clock, self.sleep = clock, sleep
        self.decoder, self.observer = StreamDecoder(), Observer()
        self.last_write = None
        self.pending = False
        self.unmatched_responses = 0

    def request(self, opcode: int, payload: bytes = b"") -> Frame:
        if self.pending:
            raise LinkError("이전 요청이 아직 처리 중입니다.")
        ident = self.next_id
        wire = encode_request(ident, opcode, payload)
        self.next_id = ident % 65535 + 1
        self.pending = True
        timeout = 1.5 if opcode in (0x10, 0x20, 0x21) else 0.5
        try:
            for _attempt in range(3):
                if self.last_write is not None:
                    self.sleep(max(0.0, self.last_write + 0.2 - self.clock()))
                if self.port.write(wire) != len(wire):
                    raise LinkError("UART 요청을 모두 보내지 못했습니다.")
                self.last_write = self.clock()
                deadline = self.last_write + timeout
                while self.clock() < deadline:
                    frames = self.decoder.feed(self.port.read(256))
                    matched = None
                    for frame in frames:
                        self.observer.observe(frame)
                        if frame.kind == EVENT and frame.code == 1 and opcode in (0x10, 0x20, 0x21):
                            raise LinkError("장치 재부팅을 관측했습니다. 변경 명령을 재전송하지 않고 상태를 다시 확인해야 합니다.")
                        if frame.kind == RESPONSE:
                            if frame.transaction_id == ident and frame.code == opcode:
                                matched = frame
                            else:
                                self.unmatched_responses += 1
                    if matched is not None:
                        if matched.result:
                            raise DeviceError(matched.result)
                        return matched
            raise LinkError("응답 시간 초과: 같은 요청을 최대 2회 재전송했습니다.")
        finally:
            self.pending = False

    def ping(self):
        token = secrets.token_bytes(4)
        frame = self.request(1, token)
        if frame.payload != token:
            raise ProtocolError("PING 토큰이 일치하지 않습니다.")

    def status(self) -> Frame:
        return self.request(3)

    def stop(self) -> Frame:
        status = self.status()
        session = struct.unpack_from("<I", status.payload, 8)[0]
        response = self.request(0x21, struct.pack("<I", session))
        if struct.unpack_from("<I", response.payload)[0] != session:
            raise ProtocolError("STOPPED 세션이 요청과 일치하지 않습니다.")
        return response


def decode_info(payload: bytes) -> dict:
    if len(payload) != 32:
        raise ProtocolError("INFO 길이 오류")
    major, minor, caps, max_items, max_payload, profiles, reserved, baud, build = struct.unpack_from("<6BHII", payload)
    if major != 1 or minor != 0 or caps & ~7 or max_items != 32 or max_payload != 48 or profiles & ~7 or reserved or baud != 250000:
        raise ProtocolError("INFO 규격 또는 예약값 불일치")
    return {"프로토콜": f"{major}.{minor}", "기능 비트": caps, "프로파일 비트": profiles,
            "보레이트": baud, "빌드 코드": build,
            "펌웨어 태그": payload[16:32].split(b"\0", 1)[0].decode("ascii", "replace")}


def decode_status(payload: bytes) -> dict:
    if len(payload) != 48 or payload[0] > 6 or payload[1] & ~15 or payload[3] > 4 or payload[43] or payload[46:48] != b"\0\0":
        raise ProtocolError("STATUS 길이·상태·예약값 오류")
    values = struct.unpack_from("<9I", payload, 4)
    names = ["epoch", "세션", "설정 ID", "생성 DATA 패킷", "센서 손실 하한", "송신 폐기 항목",
             "I²C 오류", "수신 프레임 오류", "센서 재시작"]
    result = dict(zip(names, values))
    result.update({"상태": STATE_NAMES[payload[0]], "플래그": payload[1], "최근 오류": payload[2],
                   "리셋 원인": payload[3], "FIFO 최대 항목": struct.unpack_from("<H", payload, 40)[0],
                   "송신 큐 최대 점유": payload[42], "마지막 DATA 순번": struct.unpack_from("<H", payload, 44)[0]})
    return result


def decode_config(payload: bytes) -> dict:
    if len(payload) != 16:
        raise ProtocolError("CONFIG 길이 오류")
    config_id = struct.unpack_from("<I", payload)[0]
    config = payload[4:]
    if not config_id or config[0] != 1 or config[1] > 2 or config[7] != 1 or config[8:] != bytes(4):
        raise ProtocolError("CONFIG 필드 또는 예약값 오류")
    if (config[1] == 2 and config[2] not in (1, 2, 3)) or (config[1] != 2 and config[2]):
        raise ProtocolError("CONFIG의 LED 선택 오류")
    if config[6] > 3:
        raise ProtocolError("CONFIG의 ADC 범위 코드 오류")
    if config[1] == 2 and any(config[3 + index] for index in range(3) if index + 1 != config[2]):
        raise ProtocolError("CONFIG의 비활성 LED 전류는 0이어야 합니다.")
    return {"설정 ID": config_id, "스키마": config[0], "프로파일": config[1], "단일 LED": config[2],
            "Green 전류 코드": config[3], "IR 전류 코드": config[4], "Red 전류 코드": config[5],
            "ADC 범위 코드": config[6], "타임스탬프": True}


def decode_stop(payload: bytes) -> dict:
    if len(payload) != 24:
        raise ProtocolError("STOPPED 길이 오류")
    session, seq, flags, sent, lost, dropped, discarded = struct.unpack("<IHHIIII", payload)
    if flags & ~3 or bool(flags & 1) != (sent == 0) or (flags & 1 and seq != 65535) or (flags & 2 and discarded != 0xFFFFFFFF):
        raise ProtocolError("STOPPED 플래그와 통계 불일치")
    return {"세션": session, "마지막 DATA 순번": seq, "정지 플래그": flags, "송신 DATA 패킷": sent,
            "센서 손실 하한": lost, "송신 폐기 항목": dropped,
            "정지 폐기 항목": "불명" if flags & 2 else discarded, "정지 확인": True}


def validate_file(path: Path) -> tuple[dict, int]:
    decoder, observer = StreamDecoder(), Observer()
    byte_count = frame_count = 0
    with path.open("rb") as source:
        while chunk := source.read(65536):
            byte_count += len(chunk)
            for frame in decoder.feed(chunk):
                frame_count += 1
                observer.observe(frame)
    decoder.finish()
    result = observer.summary()
    result.update({"입력 바이트": byte_count, "유효 프레임": frame_count,
                   "프레임 오류": decoder.errors, "잘린 프레임": decoder.truncated,
                   "주의": "STARTED가 없는 DATA 구간과 STOPPED 없이 끊긴 구간은 미확정입니다. 뒤의 BOOT·정지 응답으로 앞선 구간을 소급 확정하지 않습니다. 실물 통신 품질은 별도 시험이 필요합니다."})
    bad = (decoder.errors or observer.direction_errors or observer.sequence_missing
           or observer.sequence_reordered or observer.sensor_lost_min
           or observer.data_error_flags or observer.fatals or observer.data_after_stop
           or observer.stopped_sensor_lost_min or observer.stopped_tx_dropped_items)
    return result, 3 if bad else (4 if observer.boundary_unconfirmed() else (0 if frame_count else 2))


def _serial_module():
    try:
        import serial
    except ImportError as exc:
        raise LinkError("pyserial이 필요합니다. 사용할 Python에서 python -m pip install pyserial 명령으로 설치하세요.") from exc
    return serial


class KoreanParser(argparse.ArgumentParser):
    def error(self, message):
        raise ProtocolError("명령 인수가 올바르지 않습니다. --help로 사용법을 확인하세요.")

    def format_help(self):
        return super().format_help().replace("usage:", "사용법:")

    def format_usage(self):
        return super().format_usage().replace("usage:", "사용법:")


def build_parser():
    parser = KoreanParser(add_help=False, description="최초 보드 기동용 조회·정지 도구입니다. 측정 시작·수집 기록·GUI는 아직 구현하지 않았습니다.")
    parser.add_argument("-h", "--help", action="help", help="사용법 표시")
    parser._positionals.title = "명령"
    parser._optionals.title = "옵션"
    subs = parser.add_subparsers(dest="command", required=True, title="사용 가능한 명령", metavar="명령")
    for name, help_text in [("ports", "직렬 포트 목록"), ("info", "PING과 장치 정보 조회"),
                            ("status", "상태와 누적 통계 조회"), ("config-show", "유효 측정 설정 조회"),
                            ("stop", "현재 세션 안전 정지"), ("validate", "수신 원본 파일 검사")]:
        command = subs.add_parser(name, add_help=False, help=help_text, description=help_text)
        command._optionals.title = "옵션"
        command.add_argument("-h", "--help", action="help", help="사용법 표시")
        if name not in ("ports", "validate"):
            command.add_argument("--port", required=True, metavar="포트", help="직렬 포트 이름, 예: COM5")
        if name == "validate":
            command.add_argument("--in", dest="input", type=Path, required=True, metavar="파일", help="검사할 rx.bin 경로")
    return parser


def main(argv=None) -> int:
    try:
        args = build_parser().parse_args(argv)
        if args.command == "validate":
            result, code = validate_file(args.input)
            print(json.dumps(result, ensure_ascii=False, indent=2))
            return code
        serial = _serial_module()
        if args.command == "ports":
            from serial.tools.list_ports import comports
            ports = [{"포트": item.device, "설명": item.description} for item in sorted(comports())]
            print(json.dumps(ports, ensure_ascii=False, indent=2))
            return 0
        with serial.Serial(args.port, baudrate=250000, bytesize=serial.EIGHTBITS,
                           parity=serial.PARITY_NONE, stopbits=serial.STOPBITS_ONE,
                           timeout=0.02, write_timeout=0.5, xonxoff=False,
                           rtscts=False, dsrdtr=False) as port:
            link = Link(port)
            if args.command == "info":
                link.ping()
                result = decode_info(link.request(2).payload)
            elif args.command == "status":
                result = decode_status(link.status().payload)
            elif args.command == "config-show":
                result = decode_config(link.request(4).payload)
            else:
                result = decode_stop(link.stop().payload)
            result["관측 통계"] = link.observer.summary()
            result["수신 프레임 오류"] = link.decoder.errors
            result["다른 요청 응답"] = link.unmatched_responses
            print(json.dumps(result, ensure_ascii=False, indent=2))
            return 0
    except DeviceError as exc:
        print(str(exc), file=sys.stderr)
        return 2
    except ProtocolError as exc:
        print(str(exc), file=sys.stderr)
        return 2
    except (LinkError, OSError) as exc:
        print(f"통신·파일 오류: {exc}", file=sys.stderr)
        return 4
    except KeyboardInterrupt:
        print("사용자가 중단했습니다. 장치 정지는 확인되지 않았습니다.", file=sys.stderr)
        return 4


if __name__ == "__main__":
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8")
    raise SystemExit(main())
