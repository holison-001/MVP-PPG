"""외부 디버그 패드의 실제 구리 경로가 TVS 신호 랜드를 경유하는지 검사한다.

KiCad 도형 API로 TVS 랜드 영역을 해당 층의 모든 신호 구리에서 뺀 뒤
남은 조각·비아·도금 홀의 연결망을 검사한다. 패드 객체만 제거하면 랜드
안에서 만나는 배선이 그대로 이어져 정상 경로를 우회로 오인할 수 있다.
파일은 변경하지 않으며, 연결 구조 검사이지 ESD 과도 응답 해석은 아니다.
"""

import argparse
import gc
import hashlib
import json
from pathlib import Path

import pcbnew as k

gc.disable()

POLYGON_ERROR_MM = .000003
CONTACT_TOLERANCE_MM = .000005


# D8 remains on B.Cu, so its J9-to-D8 entry path may contain signal vias.
FLOW_RULES = (
    ('/SWDIO', 'J7.1', 'D6.1', 'U2.16', True),
    ('/SWCLK', 'J8.1', 'D7.1', 'U2.17', True),
    ('/NRST', 'J9.1', 'D8.1', 'U2.4', False),
)


def _uid(item):
    return item.m_Uuid.AsString()


def _cluster(board, source, target):
    if not board.BuildConnectivity():
        raise RuntimeError('KiCad could not build the copper connectivity index')
    # GetConnectedItems is the whole connected cluster; GetConnectedPads and
    # GetConnectedTracks return only immediate contacts and are insufficient.
    items = list(board.GetConnectivity().GetConnectedItems(source))
    ids = {_uid(item) for item in items}
    vias = sorted(_uid(item) for item in items
                  if item.GetClass() == 'PCB_VIA' and item.GetNetname() == source.GetNetname())
    return {
        'source_found': _uid(source) in ids,
        'source_reaches_IC': _uid(target) in ids,
        'source_reaches_vias': vias,
        'source_via_count': len(vias),
        'connected_item_count': len(ids),
    }


def _polygon(item, layer, outside=True):
    poly = k.SHAPE_POLY_SET()
    item.TransformShapeToPolygon(poly, layer, 0, k.FromMM(POLYGON_ERROR_MM),
                                 k.ERROR_OUTSIDE if outside else k.ERROR_INSIDE)
    return poly


def _geometric_cluster(board, source, target, signal_pad=None):
    """랜드 전체를 절단한 다층 구리 연결망. 외부 도형 라이브러리는 쓰지 않는다."""
    net = source.GetNetname()
    enabled = set(board.GetEnabledLayers().CuStack())
    cut_layers = set(signal_pad.GetLayerSet().Seq()) & enabled if signal_pad else set()
    if signal_pad is not None and len(cut_layers) != 1:
        raise RuntimeError('TVS 신호 랜드는 구리층 하나에 있는 SMD 패드여야 함')
    cut_layer = next(iter(cut_layers)) if cut_layers else None
    cut = _polygon(signal_pad, cut_layer, outside=False) if signal_pad else None
    nodes = []
    items = [p for fp in board.GetFootprints() for p in fp.Pads()
             if p.GetNetname() == net]
    items.extend(t for t in board.GetTracks() if t.GetNetname() == net)
    items.extend(z for z in board.Zones() if z.GetNetname() == net and z.IsFilled())
    for item in items:
        # 랜드 자체는 제거한다. 그 외 배선·패드·비아·푸어는 영역 차집합을 쓴다.
        if signal_pad is not None and _uid(item) == _uid(signal_pad):
            continue
        is_via = item.GetClass() == 'PCB_VIA'
        plated = is_via or (isinstance(item, k.PAD) and item.GetAttribute() == k.PAD_ATTRIB_PTH)
        for layer in sorted(set(item.GetLayerSet().Seq()) & enabled):
            poly = (item.GetFilledPolysList(layer).CloneDropTriangulation()
                    if isinstance(item, k.ZONE) else _polygon(item, layer))
            if cut is not None and layer == cut_layer and poly.BBox().Intersects(cut.BBox()):
                poly.BooleanSubtract(cut)
            # 같은 배선 객체라도 절단 뒤 남은 도형들은 별개의 노드여야 한다.
            for index in range(poly.OutlineCount()):
                piece = poly.UnitSet(index)
                nodes.append({'uid': _uid(item), 'layer': layer,
                              'poly': piece, 'box': piece.BBox(k.FromMM(CONTACT_TOLERANCE_MM)), 'via': is_via,
                              'plated': plated})
    edges = [set() for _ in nodes]
    tolerance = k.FromMM(CONTACT_TOLERANCE_MM)
    for i, a in enumerate(nodes):
        for j in range(i):
            b = nodes[j]
            touching = (a['box'].Intersects(b['box']) and a['poly'].Collide(b['poly'], tolerance) if a['layer'] == b['layer']
                        else a['plated'] and a['uid'] == b['uid'])
            if touching:
                edges[i].add(j)
                edges[j].add(i)
    reached = {i for i, node in enumerate(nodes) if node['uid'] == _uid(source)}
    pending = list(reached)
    while pending:
        for j in edges[pending.pop()]:
            if j not in reached:
                reached.add(j)
                pending.append(j)
    reached_ids = {nodes[i]['uid'] for i in reached}
    vias = sorted({nodes[i]['uid'] for i in reached if nodes[i]['via']})
    return {
        'source_found': _uid(source) in reached_ids,
        'source_reaches_IC': _uid(target) in reached_ids,
        'source_reaches_vias': vias,
        'source_via_count': len(vias),
        'connected_item_count': len(reached_ids),
        'polygon_node_count': len(nodes),
        'reached_polygon_node_count': len(reached),
    }


def check_esd_flow(board_path):
    """Return a read-only report with typed errors for the saved PCB file."""
    path = Path(board_path).resolve()
    errors = []
    checks = {}
    scratch_boards = []

    def error(code, message, tvs=None):
        errors.append({'code': code, 'message': message, 'TVS_signal_pad': tvs})

    if not path.is_file():
        error('ESD_BOARD_MISSING', f'ESD flow check requires a saved PCB: {path}')
        return {'ok': False, 'checked_paths': 0, 'required_paths': len(FLOW_RULES),
                'error_count': len(errors), 'checks': checks, 'errors': errors}

    board_hash = hashlib.sha256(path.read_bytes()).hexdigest()
    try:
        for net, source_name, tvs_name, target_name, forbid_entry_vias in FLOW_RULES:
            board = k.LoadBoard(str(path))
            if board is None or not hasattr(board, 'GetFootprints'):
                raise RuntimeError('KiCad could not load the scratch board')
            scratch_boards.append(board)
            pads = {}
            for footprint in board.GetFootprints():
                for pad in footprint.Pads():
                    name = f'{footprint.GetReference()}.{pad.GetNumber()}'
                    pads.setdefault(name, []).append((footprint, pad))

            invalid = False
            for name in (source_name, tvs_name, target_name):
                matches = pads.get(name, [])
                if len(matches) != 1:
                    error('ESD_PAD_COUNT', f'{name}: expected one pad, found {len(matches)}', tvs_name)
                    invalid = True
                elif matches[0][1].GetNetname() != net:
                    error('ESD_PAD_NET', f'{name}: expected {net}, got {matches[0][1].GetNetname()}', tvs_name)
                    invalid = True
            if invalid:
                continue

            source = pads[source_name][0][1]
            target = pads[target_name][0][1]
            footprint, signal_pad = pads[tvs_name][0]
            normal = _cluster(board, source, target)
            geometric_normal = _geometric_cluster(board, source, target)
            if (normal['source_reaches_IC'] != geometric_normal['source_reaches_IC']
                    or normal['source_reaches_vias'] != geometric_normal['source_reaches_vias']):
                error('ESD_GEOMETRY_CONNECTIVITY_MISMATCH',
                      f'{tvs_name}: 절단 전 도형 연결망과 KiCad 연결망이 다름', tvs_name)
            omitted = _geometric_cluster(board, source, target, signal_pad)

            landing_required = normal['source_reaches_IC'] and not omitted['source_reaches_IC']
            no_entry_vias = not omitted['source_reaches_vias']
            checks[tvs_name] = {
                'net': net, 'source': source_name, 'target': target_name,
                'normal': normal,
                'geometric_normal': geometric_normal,
                'without_TVS_signal_pad_copper': omitted,
                'cut_method': '실제 TVS 랜드 영역을 같은 층의 모든 신호 구리에서 제거',
                'TVS_landing_is_required_for_IC_path': landing_required,
                'no_via_before_TVS': no_entry_vias,
                'no_via_before_TVS_required': forbid_entry_vias,
                'entry_via_policy': 'none' if forbid_entry_vias else 'allowed: D8 is on B.Cu',
            }
            if not normal['source_reaches_IC']:
                error('ESD_PATH_DISCONNECTED', f'{source_name} does not reach {target_name}', tvs_name)
            if omitted['source_reaches_IC']:
                error('ESD_TVS_PAD_BYPASS', f'{source_name} reaches {target_name} without {tvs_name} copper', tvs_name)
            if forbid_entry_vias and not no_entry_vias:
                error('ESD_VIA_BEFORE_TVS', f'{source_name} reaches {omitted["source_via_count"]} signal via(s) before {tvs_name}', tvs_name)
    except (RuntimeError, AttributeError, TypeError) as exc:
        error('ESD_CONNECTIVITY_CHECK_FAILED', str(exc))

    if hashlib.sha256(path.read_bytes()).hexdigest() != board_hash:
        error('ESD_BOARD_CHANGED', 'PCB changed while the ESD flow check was running')
    return {
        'ok': not errors,
        'board_sha256': board_hash,
        'checked_paths': len(checks),
        'required_paths': len(FLOW_RULES),
        'error_count': len(errors),
        'checks': checks,
        'errors': errors,
        'method': 'KiCad 도형 차집합으로 TVS 랜드 영역을 제거한 다층 구리 연결망 검사. ESD 과도 응답 해석은 아님.',
        'polygon_error_mm': POLYGON_ERROR_MM,
        'contact_tolerance_mm': CONTACT_TOLERANCE_MM,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('board', type=Path)
    parser.add_argument('--json', dest='report', type=Path)
    args = parser.parse_args()
    result = check_esd_flow(args.board)
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    print(f'ESD flow: {"PASS" if result["ok"] else "FAIL"}; {result["checked_paths"]} paths')
    for item in result['errors']:
        print(f'ERROR [{item["code"]}]: {item["message"]}')
    return 0 if result['ok'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
