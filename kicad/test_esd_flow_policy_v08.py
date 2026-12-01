"""TVS 랜드 절단 검사: 연속 배선 정상 사례와 실제 우회 배선 음성 대조군."""

import argparse
import gc
import hashlib
import json
from pathlib import Path
import tempfile

import pcbnew as k

from esd_flow_policy_v08 import _cluster, _geometric_cluster, check_esd_flow

gc.disable()


def point(x, y):
    return k.VECTOR2I(k.FromMM(x), k.FromMM(y))


def track(board, net, start, end, layer):
    item = k.PCB_TRACK(board)
    item.SetStart(start)
    item.SetEnd(end)
    item.SetWidth(k.FromMM(.15))
    item.SetLayer(layer)
    item.SetNetCode(net)
    board.Add(item)


def continuous_track_control():
    board = k.BOARD()
    net = k.NETINFO_ITEM(board, '/TEST_ESD')
    board.Add(net)
    pads = []
    for ref, x, size in [('J_TEST', -2., .5), ('D_TEST', 0., 1.), ('U_TEST', 2., .5)]:
        fp = k.FOOTPRINT(board)
        fp.SetReference(ref)
        pad = k.PAD(fp)
        pad.SetNumber('1')
        pad.SetShape(k.PAD_SHAPE_RECT)
        pad.SetAttribute(k.PAD_ATTRIB_SMD)
        layers = k.LSET()
        layers.AddLayer(k.F_Cu)
        pad.SetLayerSet(layers)
        pad.SetSize(point(size, size))
        pad.SetPosition(point(x, 0))
        pad.SetNetCode(net.GetNetCode())
        fp.Add(pad)
        board.Add(fp)
        pads.append(pad)
    source, tvs, target = pads
    # 한 객체의 연속 배선이 랜드 중심을 관통한다. 도형 절단 뒤에는 분리돼야 한다.
    track(board, net.GetNetCode(), source.GetPosition(), target.GetPosition(), k.F_Cu)
    normal = _cluster(board, source, target)
    cut = _geometric_cluster(board, source, target, tvs)
    assert normal['source_reaches_IC'] and not cut['source_reaches_IC']
    # 같은 랜드 옆으로 돌아가는 별도 경로는 절단 뒤에도 연결되므로 차단해야 한다.
    points = [point(-2, 0), point(-2, 1), point(2, 1), point(2, 0)]
    for a, b in zip(points, points[1:]):
        track(board, net.GetNetCode(), a, b, k.F_Cu)
    bypass = _geometric_cluster(board, source, target, tvs)
    assert bypass['source_reaches_IC']
    return {'normal': normal, 'continuous_track_cut': cut, 'side_bypass_cut': bypass}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--board', type=Path, default=Path(__file__).with_name('ppg_pcb_v08.kicad_pcb'))
    parser.add_argument('--json', type=Path, required=True)
    args = parser.parse_args()
    board_path = args.board.resolve()
    original_hash = hashlib.sha256(board_path.read_bytes()).hexdigest()
    positive = check_esd_flow(board_path)
    assert positive['ok'], positive['errors']
    controls = continuous_track_control()
    board = k.LoadBoard(str(board_path))
    pads = {f'{f.GetReference()}.{p.GetNumber()}': p
            for f in board.GetFootprints() for p in f.Pads()}
    source, target = pads['J9.1'], pads['U2.4']
    # 임시 메모리 보드에만 D8을 피하는 NRST 직결 배선과 진입 비아를 추가한다.
    via = k.PCB_VIA(board)
    via.SetPosition(source.GetPosition())
    via.SetWidth(k.FromMM(.50))
    via.SetDrill(k.FromMM(.25))
    via.SetViaType(k.VIATYPE_THROUGH)
    via.SetLayerPair(k.F_Cu, k.B_Cu)
    via.SetNetCode(source.GetNetCode())
    board.Add(via)
    track(board, source.GetNetCode(), source.GetPosition(), target.GetPosition(), k.B_Cu)
    with tempfile.TemporaryDirectory(prefix='ppg_esd_negative_') as temp:
        candidate = Path(temp).resolve()/'deliberately_invalid_bypass.kicad_pcb'
        k.SaveBoard(str(candidate), board)
        negative = check_esd_flow(candidate)
    assert not negative['ok']
    assert any(e['code'] == 'ESD_TVS_PAD_BYPASS' and e['TVS_signal_pad'] == 'D8.1'
               for e in negative['errors']), negative['errors']
    assert hashlib.sha256(board_path.read_bytes()).hexdigest() == original_hash
    report = {'ok': True, 'source': str(board_path), 'source_sha256': original_hash,
              'source_unchanged': True, 'positive_real_board': positive,
              'synthetic_controls': controls, 'negative_real_board_with_bypass': negative,
              'note': '음성 대조군은 임시 사본에만 추가하고 삭제했다. 원본 회로·배선은 수정하지 않았다.'}
    args.json.parent.mkdir(parents=True, exist_ok=True)
    args.json.write_text(json.dumps(report, ensure_ascii=False, indent=2)+'\n', encoding='utf-8')
    print('ESD 검사 대조군 통과: 실제 보드 정상, 랜드 관통 연속 배선 정상, 두 우회 경로 검출')


if __name__ == '__main__':
    main()
