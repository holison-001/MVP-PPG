"""MCP1703A /MC의 실제 패키지와 PCB·회로도·생성 모델을 읽기 전용으로 대조한다.

근거: Microchip DS20005122C 12, 29–31쪽, C04-123/C04-2123 Rev E.
제조사 도면을 90도 회전한 좌표계: 몸체 X=3, Y=2 mm.
권장 랜드와 실제 금속 공차를 각각 검사한다. ERC/DRC를 대체하지 않는다.
"""

import argparse
from collections import Counter
import gc
import hashlib
import importlib.util
import json
import math
from pathlib import Path
import sys

import pcbnew as k

gc.disable()
NAME = "MCP1703A_MC_DFN8_3x2mm_P0.5mm"
FPID = "SleepBud:" + NAME
SOURCE = "Microchip DS20005122C pp.12,29–31; C04-123/C04-2123 Rev E"
SOURCE_URL = "https://ww1.microchip.com/downloads/aemDocuments/documents/APID/ProductDocuments/DataSheets/MCP1703-Data-Sheet-DS20005122.pdf"
PIN_POSITIONS = {
    "1": (-1.5, -.75), "2": (-1.5, -.25), "3": (-1.5, .25), "4": (-1.5, .75),
    "5": (1.5, .75), "6": (1.5, .25), "7": (1.5, -.25), "8": (1.5, -.75), "9": (0., 0.),
}
PARTS = {"U4": "MCP1703A-5002E/MC", "U5": "MCP1703A-3302E/MC"}
PIN_NETS = {
    "U4": {"1": "5V_LED", "2": None, "3": None, "4": "GND", "5": None,
           "6": None, "7": None, "8": "12V", "9": "GND"},
    "U5": {"1": "3V3", "2": None, "3": None, "4": "GND", "5": None,
           "6": None, "7": None, "8": "5V_LED", "9": "GND"},
}


def xy(v):
    return [k.ToMM(v.x), k.ToMM(v.y)]


def close(actual, expected):
    return len(actual) == len(expected) and all(
        math.isclose(a, e, abs_tol=2e-6) for a, e in zip(actual, expected))


def footprint_id(fp):
    return f"{fp.GetFPID().GetLibNickname()}:{fp.GetFPID().GetLibItemName()}"


def geometry(fp, errors, label):
    # B면 미러·배치각을 제거한 복사본만 검사한다. 원본은 변경하지 않는다.
    scratch = k.BOARD()
    local = k.FOOTPRINT(fp)
    local.SetParent(scratch)
    local.SetLayerAndFlip(k.F_Cu)
    local.SetOrientationDegrees(0)
    local.SetPosition(k.VECTOR2I(0, 0))
    pads = list(local.Pads())
    numbered = [p for p in pads if p.GetNumber()]
    counts = Counter(p.GetNumber() for p in numbered)
    if counts != Counter({n: 1 for n in PIN_POSITIONS}):
        errors.append(f"{label}: 1~9번 패드가 각각 한 개여야 함: {dict(counts)}")
    rows = []
    for pad in numbered:
        n = pad.GetNumber()
        if n not in PIN_POSITIONS:
            continue
        size = [1.75, 1.55] if n == "9" else [.85, .30]
        shape = k.PAD_SHAPE_RECT if n == "9" else k.PAD_SHAPE_OVAL
        layers = {k.F_Cu, k.F_Mask} | (set() if n == "9" else {k.F_Paste})
        row = {"pin": n, "position_mm": xy(pad.GetPosition()),
               "size_mm": xy(pad.GetSize()), "angle_deg": pad.GetOrientationDegrees(),
               "shape": int(pad.GetShape())}
        rows.append(row)
        if not close(row["position_mm"], PIN_POSITIONS[n]):
            errors.append(f"{label}.{n}: 패드 중심/피치가 /MC 권장 랜드와 다름")
        if not close(row["size_mm"], size) or pad.GetShape() != shape:
            errors.append(f"{label}.{n}: 패드 크기/형상이 /MC 권장 랜드와 다름")
        if abs(math.remainder(pad.GetOrientationDegrees(), 180)) > 1e-6:
            errors.append(f"{label}.{n}: 패드 장축 방향이 패키지 기준과 다름")
        if pad.GetAttribute() != k.PAD_ATTRIB_SMD or set(pad.GetLayerSet().Seq()) != layers:
            errors.append(f"{label}.{n}: 패드 속성 또는 구리/마스크/페이스트 층 오류")
        margin = pad.GetLocalSolderMaskMargin()
        if margin is not None and not math.isclose(k.ToMM(margin), .025, abs_tol=1e-6):
            errors.append(f"{label}.{n}: 개별 패드 마스크 여유가 검증 기준과 다름")
    paste = [p for p in pads if not p.GetNumber()]
    actual_apertures = sorted(tuple(round(v, 6) for v in xy(p.GetPosition())) for p in paste)
    expected_apertures = sorted((x, y) for x in [-.45, .45] for y in [-.40, .40])
    if actual_apertures != expected_apertures or any(
        not close(xy(p.GetSize()), [.70, .60]) or set(p.GetLayerSet().Seq()) != {k.F_Paste}
        or p.GetShape() != k.PAD_SHAPE_RECT or p.GetNetname() for p in paste
    ):
        errors.append(f"{label}: EP 페이스트는 무번호·비구리 0.70×0.60 mm 창 네 개여야 함")
    margin = local.GetLocalSolderMaskMargin()
    if margin is None or not math.isclose(k.ToMM(margin), .025, abs_tol=1e-6):
        errors.append(f"{label}: 풋프린트 마스크 확장 0.025 mm가 명시되지 않음")
    bounds = {}
    for name, layer, expected in [("body", k.F_Fab, [-1.5, -1., 1.5, 1.])]:
        pts = [xy(v) for s in local.GraphicalItems()
               if isinstance(s, k.PCB_SHAPE) and s.GetLayer() == layer
               for v in [s.GetStart(), s.GetEnd()]]
        box = [min(v[0] for v in pts), min(v[1] for v in pts),
               max(v[0] for v in pts), max(v[1] for v in pts)] if pts else []
        bounds[name] = box
        if not close(box, expected):
            errors.append(f"{label}: F.Fab 몸체 외곽이 3.00×2.00 mm와 다름")
    return {"pads": rows, "bounds_mm": bounds, "paste_aperture_count": len(paste)}


def world_polygon(fp, bounds):
    """정규 F면 좌표의 사각형을 실제 PCB의 위치·회전·B면 미러로 변환한다."""
    x0, y0, x1, y1 = bounds
    angle = math.radians(fp.GetOrientationDegrees())
    c, s = math.cos(angle), math.sin(angle)
    origin = fp.GetPosition()
    poly = k.SHAPE_POLY_SET()
    poly.NewOutline()
    for x, y in [(x0, y0), (x1, y0), (x1, y1), (x0, y1)]:
        y = -y if fp.IsFlipped() else y
        poly.Append(k.VECTOR2I(origin.x + k.FromMM(c*x + s*y),
                              origin.y + k.FromMM(-s*x + c*y)))
    return poly


def physical_metal(board, fp, errors):
    """실제 금속의 최대 외접 범위에 다른 네트의 구리가 겹치는지 검사한다.

    독립 최대치를 사용한 보수적 포락선이다. 제조사 K>=0.20 mm 조건으로
    최대 길이와 EP 최대 크기가 동시에 실현된다고 해석하지 않는다.
    마스크 아래 배선도 위험으로 기록하며 현물 단락의 실측 증명은 아니다.
    """
    ref, layer = fp.GetReference(), fp.GetLayer()
    nets = PIN_NETS[ref]
    maximum = {"9": [-.875, -.775, .875, .775]}
    minimum = {"9": [-.750, -.650, .750, .650]}
    for n in ["1", "4", "8"]:
        x, y = PIN_POSITIONS[n]
        maximum[n] = [-1.5, y-.15, -1.0, y+.15] if x < 0 else [1.0, y-.15, 1.5, y+.15]
        minimum[n] = [-1.5, y-.10, -1.2, y+.10] if x < 0 else [1.2, y-.10, 1.5, y+.10]
    report = {"max_metal_bounds_mm": maximum, "min_metal_bounds_mm": minimum,
              "minimum_terminal_ep_gap_mm": .20, "overlaps": [], "minimum_contact": {}}
    pads = {p.GetNumber(): p for p in fp.Pads() if p.GetNumber()}
    candidates = []
    for owner in board.GetFootprints():
        for pad in owner.Pads():
            if layer in set(pad.GetLayerSet().Seq()):
                candidates.append((f"{owner.GetReference()}.{pad.GetNumber() or '무번호'}",
                                   pad.GetNetname(), pad.GetEffectiveShape(layer)))
    for track in board.GetTracks():
        if layer in set(track.GetLayerSet().Seq()):
            candidates.append((f"{track.GetClass()}:{track.m_Uuid.AsString()}",
                               track.GetNetname(), track.GetEffectiveShape(layer)))
    for zone in board.Zones():
        if layer in set(zone.GetLayerSet().Seq()) and zone.IsFilled():
            candidates.append((f"ZONE:{zone.m_Uuid.AsString()}", zone.GetNetname(),
                               zone.GetFilledPolysList(layer)))
    for n, limits in maximum.items():
        max_poly = world_polygon(fp, limits)
        expected = nets[n]
        target = pads.get(n)
        contact = bool(target is not None and world_polygon(fp, minimum[n]).Collide(target.GetEffectiveShape(layer)))
        report["minimum_contact"][n] = contact
        if not contact:
            errors.append(f"{ref}.{n}: 최소 실금속 범위와 대상 패드 접촉 없음")
        for name, net, shape in candidates:
            if net.lstrip('/') == expected:
                continue
            if max_poly.Collide(shape):
                entry = {"physical_pin": n, "expected_net": expected, "copper": name, "copper_net": net}
                report["overlaps"].append(entry)
                errors.append(f"{ref}.{n}: 실금속 포락선이 다른 네트 구리와 겹침: {name} ({net})")
    return report


def check_mcp1703a(board, metadata, design, library=None):
    directory = Path(__file__).resolve().parent
    library = Path(library or directory/"SleepBud.pretty")
    errors = []
    report = {"ok": False, "source": SOURCE, "source_url": SOURCE_URL,
              "expected_fpid": FPID, "errors": errors, "components": {},
              "scope_note": "제조사 형상·전기 접속 검증이며 DRC/현물 검사/열 검증을 대체하지 않음"}
    library_file = library/(NAME+".kicad_mod")
    if not library_file.is_file():
        errors.append(f"프로젝트 /MC 라이브러리 파일 없음: {library_file}")
    else:
        report["library_sha256"] = hashlib.sha256(library_file.read_bytes()).hexdigest()
        fp = k.FootprintLoad(str(library.resolve()), NAME)
        if fp is None:
            errors.append("프로젝트 /MC 라이브러리를 읽을 수 없음")
        else:
            report["library_geometry"] = geometry(fp, errors, "라이브러리")
    for ref, nets in PIN_NETS.items():
        targets = [f for f in board.GetFootprints() if f.GetReference() == ref]
        if len(targets) != 1:
            errors.append(f"{ref}: PCB에 정확히 한 개가 있어야 함")
            continue
        fp = targets[0]
        comp = metadata["components"].get(ref, {})
        model = design.COMPONENTS.get(ref, {})
        if footprint_id(fp) != FPID or comp.get("footprint") != FPID:
            errors.append(f"{ref}: PCB·회로도는 검증된 프로젝트 /MC 풋프린트를 사용해야 함")
        if fp.GetValue() != PARTS[ref] or comp.get("value") != PARTS[ref]:
            errors.append(f"{ref}: PCB·회로도의 완전한 주문 품번이 {PARTS[ref]}와 다름")
        if model.get("fp") != NAME or model.get("lib") not in {"custom", "SleepBud"}:
            errors.append(f"{ref}: design_v08 생성 모델의 풋프린트가 검증된 /MC와 다름")
        if model.get("value") != PARTS[ref] or model.get("pins") != nets:
            errors.append(f"{ref}: 생성 모델의 품번 또는 제조사 핀맵 불일치")
        if fp.GetLayer() != k.B_Cu:
            errors.append(f"{ref}: 승인된 바닥면 배치를 유지해야 함")
        for number, net in nets.items():
            sch_net = metadata["pad_nets"].get((ref, number), "")
            good = sch_net.startswith("unconnected-") if net is None else sch_net.lstrip('/') == net
            if not good:
                errors.append(f"{ref}.{number}: 회로도 접속이 제조사 핀맵과 다름 ({sch_net!r})")
            physical = [p for p in fp.Pads() if p.GetNumber() == number]
            if len(physical) == 1 and physical[0].GetNetname() != sch_net:
                errors.append(f"{ref}.{number}: PCB 네트와 회로도 네트가 다름")
        report["components"][ref] = {"geometry": geometry(fp, errors, ref),
                                      "physical_metal": physical_metal(board, fp, errors)}
    report["ok"] = not errors
    return report


def check_invariants(board, baseline):
    expected = json.loads(Path(baseline).read_text(encoding="utf-8"))
    fps = list(board.GetFootprints())
    errors = []
    if board.GetCopperLayerCount() != expected["copper_layers"]:
        errors.append("수정 전 기준과 구리층 개수가 다름")
    if not math.isclose(k.ToMM(board.GetDesignSettings().GetBoardThickness()), expected["thickness_mm"], abs_tol=1e-6):
        errors.append("수정 전 기준과 보드 두께가 다름")
    if sorted(f.GetReference() for f in fps) != expected["references"]:
        errors.append("수정 전 기준과 부품 참조 목록이 다름")
    nets = {f.GetReference()+"."+p.GetNumber():p.GetNetname()
            for f in fps for p in f.Pads() if p.GetNumber()}
    if nets != expected["pad_nets"]:
        errors.append("수정 전 기준과 패드-네트 연결이 다름")
    top = {f.GetReference():{"xy_mm":xy(f.GetPosition()), "angle_deg":f.GetOrientationDegrees(),
                            "fpid":footprint_id(f)} for f in fps if f.GetLayer()==k.F_Cu}
    if top != expected["top_placement"]:
        errors.append("수정 전 기준과 탑면 부품 위치/각도/풋프린트가 다름")
    return {"ok": not errors, "errors": errors, "baseline": str(Path(baseline).resolve())}


def main():
    directory = Path(__file__).resolve().parent
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--board", type=Path, default=directory/"ppg_pcb_v08.kicad_pcb")
    p.add_argument("--schematic", type=Path, default=directory/"ppg_pcb_v08.kicad_sch")
    p.add_argument("--design", type=Path, default=directory/"design_v08.py")
    p.add_argument("--library", type=Path, default=directory/"SleepBud.pretty")
    p.add_argument("--baseline", type=Path)
    p.add_argument("--json", type=Path)
    a = p.parse_args()
    from schematic_metadata import load_schematic_metadata
    files = [a.board, a.schematic, a.design]
    initial = {str(f.resolve()):hashlib.sha256(f.read_bytes()).hexdigest() for f in files}
    spec = importlib.util.spec_from_file_location("mc_checked_design", a.design)
    design = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(design)
    board = k.LoadBoard(str(a.board.resolve()))
    report = check_mcp1703a(board, load_schematic_metadata(a.schematic), design, a.library)
    report["input_sha256"] = initial
    if a.baseline:
        report["invariants"] = check_invariants(board, a.baseline)
        report["errors"].extend(report["invariants"]["errors"])
    for f in files:
        if hashlib.sha256(f.read_bytes()).hexdigest() != initial[str(f.resolve())]:
            report["errors"].append(f"검증 중 입력 파일이 변경됨: {f}")
    report["ok"] = not report["errors"]
    if a.json:
        a.json.parent.mkdir(parents=True, exist_ok=True)
        a.json.write_text(json.dumps(report, ensure_ascii=False, indent=2)+"\n", encoding="utf-8")
    print(f"MCP1703A /MC 검증: {'통과' if report['ok'] else '실패'}; 오류 {len(report['errors'])}건")
    for error in report["errors"]:
        print(error)
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
