# PPG 풋프린트 재점검 — 2026-10-30

1. **추가 제조 여유 문제 1건을 발견해 보완했다.** U5 EP 옆 GND 비아의 드릴 홀이 EP 마스크 개구와 겹쳤다. GND 비아 1개를 약 0.226 mm 옮겨 개구와 홀 사이 0.206371 mm를 확보했다. 부품 42개 배치·패드·속성과 배선 트랙 242개는 바꾸지 않았다. 전층 푸어를 다시 계산했다.
2. U4·U5의 `/MC` 패키지 오적용은 현재 원본에서 교정되어 있다. 이번에는 NC까지 포함한 8개 단자와 EP 전체를 실제 보드의 바닥면 반전·회전 좌표에 적용해 독립 대조했다. 최대 금속 모형의 타넷 동박 겹침 0, 최소 단자 모형의 대응 랜드 접촉률 100%였다.
3. **전체 부품에 문제가 전혀 없다고 확정하지 않는다.** 품번 미정 15개, 권장 랜드·도형·마스크 차이 9개, 새 원문 도면 이미지 재대조가 제한된 U2·D1을 아래에 구분했다. 권장안과 다르다는 사실만으로 불량이라고 단정하지도 않는다.
4. ERC 오류·경고 0, DRC 오류 0·기존 경고 1, 미연결 0, 회로도 불일치 0이다. 실물 시험을 수행한 결과가 아니며, 거버·패널·좌표·BOM은 재출력하지 않았다.

## 1. 대상과 확정 원본

- PCB: `C:\WORK\모두의창업\2라운드\귀장착부\2차_260914\PPG_PCB_v0.8\kicad\ppg_pcb_v08.kicad_pcb`
- PCB SHA-256: `6ecb01c4b25c261f8b1177eeaa588a2399bdd461b8742e29ae4dc79dee950d23`
- 회로도: `C:\WORK\모두의창업\2라운드\귀장착부\2차_260914\PPG_PCB_v0.8\kicad\ppg_pcb_v08.kicad_sch`
- 회로도 SHA-256: `563b6a61ee801f5fd92f1d3b1c7d3af9cb3f616f5718922d68e2b00ab73e5d3c`
- 감사 시작 PCB SHA-256: `d08114116627216c4faf02b03e067e9aa3ccc1bb5c4b4610bc459989487d2610`
- 백업: `C:\WORK\모두의창업\2라운드\귀장착부\2차_260914\PPG_PCB_v0.8\backups\U5_EP_via_before_20261030_203844`
- 검사 범위: PPG 실장 부품 31개 및 납땜·검사 패드 11개. UART 보드와 현재 BOM 엑셀은 이번 재점검 범위에 포함하지 않았다.

부품별 독립 감사 JSON은 감사 시작 PCB를 대상으로 했다. 그 뒤 풋프린트 42개와 비아 이외 트랙 242개의 동일성을 비교한 뒤 GND 비아 1개만 이동한 후보를 원본에 반영했다. 최종 DRC·넷 검사·MCP 기존 검사는 후보에서 수행했으며 후보와 반영 원본의 SHA-256이 같다. 모든 MCP 단자 독립 검사는 반영 원본에서 다시 수행했다. 앞선 검사와 뒤의 검사를 같은 시점에 한 것처럼 표시하지 않았다.

## 2. U4·U5 및 비아 보완

U4 `MCP1703A-5002E/MC`, U5 `MCP1703A-3302E/MC` 모두 `SleepBud:MCP1703A_MC_DFN8_3x2mm_P0.5mm`이다. [Microchip DS20005122C](https://ww1.microchip.com/downloads/aemDocuments/documents/APID/ProductDocuments/DataSheets/MCP1703-Data-Sheet-DS20005122.pdf)의 12·29~31쪽, C04-123/C04-2123 Rev E 도면을 대조했다.

| 항목 | 확인 결과 |
|---|---|
| 본체·피치 | 정규 좌표 X 3 mm × Y 2 mm, 피치 0.50 mm |
| 랜드 | 0.85 × 0.30 mm, 두 열 중심 간격 3.00 mm |
| EP | 1.75 × 1.55 mm, GND |
| 핀 | 1 VOUT, 4 GND, 8 VIN, 9 EP GND; 2·3·5·6·7 NC |
| EP 페이스트 | 0.70 × 0.60 mm 개구 4개, 면적비 61.94% |
| 실제 금속 대조 | 모든 단자·EP 최대 모형의 타넷 겹침 0, 최소 단자 모형의 랜드 접촉률 100% |

금속 모형 검사는 명목 실장 위치에서 수행했다. 실제 실장 위치 오차·납 번짐을 포함하지 않으며, 제조사 도면에 구체적인 치수가 없는 타이바는 별도 모델링하지 않았다.

| U5 GND 비아 | 보완 전 | 보완 후 |
|---|---:|---:|
| 위치 X, Y (mm) | 24.0901, 21.2901 | 24.25, 21.45 |
| EP 동박–드릴 홀 간격 (mm) | 0.005238 | 0.231371 |
| EP 마스크 개구–드릴 홀 간격 (mm) | 0, 서로 겹침 | 0.206371 |
| 개구–홀 교차 면적 (mm²) | 0.001807 | 0 |

비아 UUID는 `5b5ac3f3-b7a1-4f21-8dd1-9f7a1ec4ee17`이며 GND·외경 0.50 mm·드릴 0.25 mm·텐팅 설정은 유지했다. 동일 GND이고 비아 텐팅이 켜져 있어도 인접 패드의 마스크 개구로 홀이 노출될 수 있다. 이 확인 절차를 `C:\WORK\모두의창업\2라운드\귀장착부\2차_260914\PPG_PCB_v0.8\AGENTS.md`의 17번 행동강령에 추가했다.

## 3. 남은 항목과 판정

| 구분 | 대상 | 판정 및 필요한 확인 |
|---|---|---|
| 품번 미정 15개 | C1·C4·C5·C6·C7·C11·C12·C13·C14·C15·C16·C17, R1·R2·R4 | 일반 패키지 크기와 연결까지만 확인. 실제 구매·실장 품번의 전극 도면 대조는 불가 |
| 권장 도형·마스크 차이 3개 | D6·D7·D8 | ESD351DPYR 패키지·핀·0.30×0.50 mm 랜드·0.70 mm 피치 일치. 현재 직각 모서리/마스크 확장 0, 제조사 도면은 R0.05 모서리 및 마스크 권고 제시. 불량 확정 아님 |
| 권장 랜드 차이 1개 | FB1 | BLM15PX601SN1D 패키지 일치. 현재 랜드 0.59×0.64 mm/안쪽 간격 0.38 mm, 제조사 권장 0.40×0.50 mm/0.40 mm. 큰 일반 랜드의 납량·열응력·공정 적합성 미확정 |
| 권장 랜드 차이 5개 | R3·R5·R6·R7·R8 | CRCW0402 HP 패키지 일치. 현재 랜드 0.54×0.64 mm/간격 0.48 mm, 권장 0.60×0.60 mm/0.45 mm. 최소 전극 접촉 존재·최대 금속의 타넷 겹침 0. 양산 공정 적합성 미확정 |
| 도면 이미지 재대조 제한 | U2·D1 | 공식 문서의 수치·핀맵·극성 대조 완료. 이번 공식 PDF 다운로드 또는 이미지 표시 제한으로 새 도면 이미지 직접 재대조 미완료 |
| 설명 문구 오류 | C17 | 회로도·PCB Description은 `U2 VDD bypass`, 실제 연결은 `5V_LED–GND`. 전기 연결·풋프린트 오류와 구분하며 이번에 문구는 변경하지 않음 |

C17은 품번 미정 15개 안에 포함된다. 표의 수를 서로 더해 불량 부품 수로 해석하지 않는다. 기존 BOM 추출 사본에 C17이 보이지 않는다는 사실만으로 현재 BOM 누락을 확정하지 않았다.

TI의 NSMD 마스크 간격 0.07 mm는 **최대값**, 선호 SMD 겹침 0.07 mm는 **최소값**이다. 현재 마스크를 단순히 “최소 0.07 mm 미달”로 판정하지 않는다. R5~R8의 최대 전극 모형과 가장 가까운 GND 동박 간격 약 0.02045 mm는 마스크로 덮인 동박까지의 거리이며, 타넷 노출 동박까지는 약 0.365 mm다. 이를 노출 동박 쇼트 결함으로 오인하지 않았다.

## 4. 42개 전체 확인 목록

| 참조 | 값 | 현재 풋프린트 | 판정 |
|---|---|---|---|
| C1 | 10 µF | `Capacitor_SMD:C_0402_1005Metric` | 제조사·품번 미정: 일반 규격까지만 확인 |
| C4 | 1 µF | `Capacitor_SMD:C_0201_0603Metric` | 제조사·품번 미정: 일반 규격까지만 확인 |
| C5 | 1 µF | `Capacitor_SMD:C_0201_0603Metric` | 제조사·품번 미정: 일반 규격까지만 확인 |
| C6 | 100 nF | `Capacitor_SMD:C_0201_0603Metric` | 제조사·품번 미정: 일반 규격까지만 확인 |
| C7 | 100 nF | `Capacitor_SMD:C_0201_0603Metric` | 제조사·품번 미정: 일반 규격까지만 확인 |
| C11 | 100 nF | `Capacitor_SMD:C_0201_0603Metric` | 제조사·품번 미정: 일반 규격까지만 확인 |
| C12 | 1 µF | `Capacitor_SMD:C_0201_0603Metric` | 제조사·품번 미정: 일반 규격까지만 확인 |
| C13 | 1 µF | `Capacitor_SMD:C_0402_1005Metric` | 제조사·품번 미정: 일반 규격까지만 확인 |
| C14 | 1 µF | `Capacitor_SMD:C_0201_0603Metric` | 제조사·품번 미정: 일반 규격까지만 확인 |
| C15 | 100 nF | `Capacitor_SMD:C_0201_0603Metric` | 제조사·품번 미정: 일반 규격까지만 확인 |
| C16 | 100 nF | `Capacitor_SMD:C_0201_0603Metric` | 제조사·품번 미정: 일반 규격까지만 확인 |
| C17 | 100 nF | `Capacitor_SMD:C_0201_0603Metric` | 제조사·품번 미정: 일반 규격까지만 확인 |
| D1 | SPHV15-01ETG | `SleepBud:TVS_SOD882_1x0.6` | 랜드 치수·핀 극성 일치, 새 원문 시각 검증 제한 |
| D6 | ESD351DPYR | `SleepBud:TI_DPY0002A_1x0.6` | 패키지·핀 일치 / 권장 도형과 마스크 방식 차이 |
| D7 | ESD351DPYR | `SleepBud:TI_DPY0002A_1x0.6` | 패키지·핀 일치 / 권장 도형과 마스크 방식 차이 |
| D8 | ESD351DPYR | `SleepBud:TI_DPY0002A_1x0.6` | 패키지·핀 일치 / 권장 도형과 마스크 방식 차이 |
| FB1 | BLM15PX601SN1D | `Inductor_SMD:L_0402_1005Metric` | 패키지 일치 / 제조사 권장 랜드 차이 |
| J1 | 12V | `SleepBud:CablePad_D1.2` | 전선 납땜 패드: 연결·동박·마스크 확인, B.Paste 포함 |
| J2 | GND | `SleepBud:CablePad_D1.2` | 전선 납땜 패드: 연결·동박·마스크 확인, B.Paste 포함 |
| J3 | TXP | `SleepBud:CablePad_D1.2` | 전선 납땜 패드: 연결·동박·마스크 확인, B.Paste 포함 |
| J4 | TXN | `SleepBud:CablePad_D1.2` | 전선 납땜 패드: 연결·동박·마스크 확인, B.Paste 포함 |
| J5 | RXP | `SleepBud:CablePad_D1.2` | 전선 납땜 패드: 연결·동박·마스크 확인, B.Paste 포함 |
| J6 | RXN | `SleepBud:CablePad_D1.2` | 전선 납땜 패드: 연결·동박·마스크 확인, B.Paste 포함 |
| J7 | SWDIO | `SleepBud:TestPad_D0.8_Front` | 탑면 검사 패드: 연결·동박·마스크 확인, 페이스트 없음 |
| J8 | SWCLK | `SleepBud:TestPad_D0.8_Front` | 탑면 검사 패드: 연결·동박·마스크 확인, 페이스트 없음 |
| J9 | NRST | `SleepBud:TestPad_D0.8_Front` | 탑면 검사 패드: 연결·동박·마스크 확인, 페이스트 없음 |
| J10 | GND | `SleepBud:TestPad_D0.8_Front` | 탑면 검사 패드: 연결·동박·마스크 확인, 페이스트 없음 |
| J11 | 3V3_VTREF | `SleepBud:TestPad_D0.8_Front` | 탑면 검사 패드: 연결·동박·마스크 확인, 페이스트 없음 |
| R1 | 4.7 kΩ | `Resistor_SMD:R_0201_0603Metric` | 제조사·품번 미정: 일반 규격까지만 확인 |
| R2 | 4.7 kΩ | `Resistor_SMD:R_0201_0603Metric` | 제조사·품번 미정: 일반 규격까지만 확인 |
| R3 | 120 Ω | `Resistor_SMD:R_0402_1005Metric` | 패키지 일치 / 제조사 권장 랜드 차이 |
| R4 | 10 kΩ | `Resistor_SMD:R_0201_0603Metric` | 제조사·품번 미정: 일반 규격까지만 확인 |
| R5 | 22 Ω | `Resistor_SMD:R_0402_1005Metric` | 패키지 일치 / 제조사 권장 랜드 차이 |
| R6 | 22 Ω | `Resistor_SMD:R_0402_1005Metric` | 패키지 일치 / 제조사 권장 랜드 차이 |
| R7 | 22 Ω | `Resistor_SMD:R_0402_1005Metric` | 패키지 일치 / 제조사 권장 랜드 차이 |
| R8 | 22 Ω | `Resistor_SMD:R_0402_1005Metric` | 패키지 일치 / 제조사 권장 랜드 차이 |
| U1 | MAXM86161EFD+ | `SleepBud:MAXM86161_OLGA-14` | 수치 및 핀맵 대조 일치 |
| U2 | STM32C011F6U6 | `Package_DFN_QFN:ST_UFQFPN-20_3x3mm_P0.5mm` | 수치 및 핀맵 대조 일치 |
| U3 | XR33194ESBTR | `SleepBud:TSOT23-6_MaxLinear` | 제조사 패키지·핀맵·권장 랜드 및 실제 단자 모형 대조 일치 |
| U4 | MCP1703A-5002E/MC | `SleepBud:MCP1703A_MC_DFN8_3x2mm_P0.5mm` | 제조사 패키지·핀맵·권장 랜드 및 실제 단자 모형 대조 일치 |
| U5 | MCP1703A-3302E/MC | `SleepBud:MCP1703A_MC_DFN8_3x2mm_P0.5mm` | 제조사 패키지·핀맵·권장 랜드 및 실제 단자 모형 대조 일치 |
| U6 | XR33183ESBTR | `SleepBud:TSOT23-6_MaxLinear` | 제조사 패키지·핀맵·권장 랜드 및 실제 단자 모형 대조 일치 |

U2의 코너 패드는 custom polygon 실제 형상까지 비교했다. 라이브러리와 동박 대칭차이 0, 마스크·페이스트 조건 동일이다. DRC 경고는 라이브러리에 있는 실크 그래픽 7개가 PCB에서 제거된 차이이며 PCB 그래픽 10개/라이브러리 17개다. U1의 INTB(14번)·GPIO(13번) 미연결은 현재 설계 기능 선택이고 물리 패드 누락이 아니다. U1 NC 6·7·8은 독립 패드로 존재한다.

J1~J6은 B.Paste가 포함된 전선 납땜 패드다. J7~J11만 페이스트가 없는 검사 패드이며 서로 혼동하지 않는다.

## 5. 최종 전기·설계 규칙 검사

- KiCad 10.0.5: ERC 오류 0·경고 0; DRC 오류 0·경고 1; 미연결 0; 회로도 불일치 0.
- 회로도와 PCB 42개 부품·번호 있는 패드 125개·네트 48개 대조 통과.
- ESD 3개 경로, 전층 GND 푸어, L1~L5 외곽 GND 연속성 검사 통과.
- 최소 선폭 0.15 mm; 비아 57개 전부 외경 0.50/드릴 0.25 mm, GND 비아 26개. L2 트랙 0개, L5 짧은 트랙 1개 유지.
- 기존 제외 규칙은 유지했다. DRC 제외: `missing_courtyard`, `track_not_centered_on_via`, `tuning_profile_track_geometries`, `footprint_filters_mismatch`, `footprint_type_mismatch`. ERC 제외: `single_global_label`, `four_way_junction`, `simulation_model_issue`, `footprint_filter`.
- 제조사 패키지 확인은 위 검사와 별도로 수행했다. 검사 제외 항목까지 모두 통과한 것으로 보고하지 않는다.

## 6. 근거 파일과 원문

이 폴더의 `FINAL_VERIFICATION.json`은 최종 원본 해시와 검사 범위를 기록한다. `u5_via_correction.json`, `after_via_drc.json`, `erc.json`, `after_via_netcheck.json`, `after_via_mcp_guard.json`, `mcp_all_terminals.json`이 최종 확인 근거다. `sensor_mcu.json`, `interfaces_pads.json`, `protection_passives.json`, `current_inventory.json`은 변경 전후 동일한 풋프린트의 개별 대조 근거다.

- U1: [MAXM86161 데이터시트](https://www.analog.com/media/en/technical-documentation/data-sheets/maxm86161.pdf), [랜드 도면](https://mds.analog.com/api/public/content/90-100106.pdf), [패키지 도면](https://mds.analog.com/api/public/content/21-100309.pdf).
- U2: [ST DS13866 Rev 5](https://www.st.com/resource/en/datasheet/stm32c011f6.pdf), 핀맵 28~30쪽·패키지 89~93쪽. 이번 도면 이미지 직접 대조 제한은 위에 명시했다.
- U3·U6: [XR33194](https://www.maxlinear.com/ds/xr33193_xr33194_xr33195.pdf), [XR33183](https://www.maxlinear.com/ds/xr33180_xr33181_xr33184.pdf), Rev 2A 11쪽 POD-00000179 Rev B. 최소 단자 모형의 접촉 면적 0.1295 mm², 최대 모형의 타넷 겹침 0. 공차 극값 모형의 최소 평면 간격 0.0505 mm를 실물 0.15 mm 간격 보장으로 해석하지 않는다.
- D1: [Littelfuse SPHV](https://www.littelfuse.com/assetdocs/littelfuse_tvs_diode_array_sphv_datasheet.pdf?assetguid=4bdc7e09-5dd4-4010-a86a-0008bb6e228c), 1·6쪽. 이번 도면 이미지 직접 대조 제한은 위에 명시했다.
- D6~D8: [TI ESD351](https://www.ti.com/lit/ds/symlink/esd351.pdf), 3·17~19쪽, DPY0002A 4224561/C.
- FB1: [Murata ENFA0018](https://www.murata.com/products/productdata/8796740059166/ENFA0018.pdf?1641439816000=), JENF243A_0018AP-01 3·4·8쪽. 제조사 서버 접근 제한으로 동일 문서의 [배포사 보관본](https://store.comet.bg/download-file.php?id=31638)을 사용해 도면과 품번 행을 확인했다.
- R3·R5~R8: [Vishay CRCW HP](https://www.vishay.com/docs/20043/crcwhpe3.pdf), 20043, 17-Mar-2026, 9쪽.

## 7. 제조 자료·실물과의 구분

현재 PCB를 수정했지만 거버·드릴·패널·부품 좌표·BOM은 재출력하지 않았고 Git 커밋·업로드도 하지 않았다. 기존 제조 파일을 수정 원본과 같은 버전으로 취급하면 안 된다. 실장된 보드의 쇼트 경로·납땜 상태·전원 동작·열 성능을 측정한 결과도 아니다.
