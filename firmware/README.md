# MVP-PPG 초기 펌웨어 0.1.0

1. 2026년 11월 1일, 개발계획 v0.4를 기준으로 STM32C011F6U6와 MAXM86161의 첫 펌웨어를 구현했다. ARM 교차 빌드와 호스트 모의시험을 수행했다. **실물 기록·기동·연속 수집은 아직 검증하지 않았다.**
2. 기본 빌드는 LED 전류의 실물 허용 상한이 미확정이므로 `profile_mask=0`이다. 조회와 안전 정지 명령을 사용할 수 있고, `SET_CONFIG`와 측정 시작은 허용하지 않는다. 임의 전류를 기본값으로 넣지 않는다.
3. 이번 작업은 `firmware` 폴더의 코드와 관련 문서에 한정한다. PCB·회로도·제조 산출물을 변경하거나 장치에 기록하지 않았다. PC GUI와 파일 수집 프로그램은 후속 구현 항목이다.

## 구현 범위

| 구분 | 현재 구현 |
|---|---|
| 보드 기동 | 내부 HSI 명목 48MHz, PA7 LOW 선설정, SWD 유지, 리셋 원인 보관 |
| UART | USART1 250000 baud, 8N1, PA11/12 → PA9/10 기능 리맵, TX DMA 채널1, RX IRQ |
| I²C | PB6/PB7, RX DMA 채널2, 호출당 총 8ms 제한, UART DMA와 병행 |
| 센서 | 주소 0x62, PART_ID 0x36 확인, shutdown·리셋·설정 읽기 확인·FIFO·재기동 |
| 통신 | CRC16/CCITT-FALSE, COBS, DATA 최대 110바이트, 제어 최대 62바이트 |
| 명령 | PING, GET_INFO, GET_STATUS, GET_CONFIG, SET_CONFIG, START, STOP, CLEAR_STATS |
| 경계 | STARTED의 UART TC 뒤 측정, 마지막 DATA의 TC 뒤 STOPPED, 복구 이벤트 TC 뒤 재개 |
| 손실 | FIFO 손실 하한, MCU 큐 폐기 항목, 수신 프레임 오류를 분리 |
| PC 도구 | 포트 목록·조회·정지·수신 원본 검사. 설정 적용·시작·파일 수집·GUI는 미구현 |

## 빌드

1. ARM GCC, CMake, Ninja가 필요하다. 현재 PC의 `C:\ST\STM32CubeCLT_1.22.0` 도구를 사용했다. 외부 CMSIS 소스는 커밋과 SHA-256을 고정해 포함하므로 빌드 중 다운로드하지 않는다. [출처와 타이밍 근거](vendor/SOURCES.md)를 확인한다.
2. PowerShell에서 다음을 실행한다.

```powershell
Set-Location -LiteralPath 'C:\WORK\모두의창업\2라운드\귀장착부\2차_260914\PPG_PCB_v0.8'
& .\firmware\scripts\verify-vendor.ps1
& .\firmware\scripts\build.ps1
```

3. 출력은 `C:\WORK\모두의창업\2라운드\귀장착부\2차_260914\PPG_PCB_v0.8\firmware\build\mvp_ppg.elf`, 같은 폴더의 `.hex`, `.bin`, `.map`이다. 빌드 스크립트는 장치에 기록하지 않는다.
4. 기본 `QualifiedProfileMask=0`, `LedCodeLimit=0`을 유지한다. 실제 LED 전류·포화·발열·ADC 범위를 검증하고 허용 상한을 정한 뒤에만 빌드 인수를 변경한다. 전류 범위 레지스터는 31mA full-scale로 고정하며, 코드와 전류의 대응은 근삿값이다. 모의시험에서 사용하는 전류 코드 상한 10은 실물 승인값이 아니다.

## PC 통신 확인

1. UART 연결 보드의 `J3.2 TX_OUT → USB-UART RX`, `J3.3 RX_IN ← USB-UART TX`, `J3.4 GND ↔ GND`로 연결한다. 3.3V TTL USB-UART를 사용한다. J3.1은 보드의 3.3V 출력이며 어댑터의 전원 출력과 연결하지 않는다. PPG 전원은 기존 공칭 9V 경로로 공급한다.
2. 사용할 Python에 `pyserial`을 설치하면 실제 포트 조회가 가능하다. `validate`와 모의시험은 `pyserial` 없이 실행할 수 있다.

```powershell
python -m pip install pyserial
python -X utf8 .\firmware\tools\ppg_link.py ports
python -X utf8 .\firmware\tools\ppg_link.py info --port COM5
python -X utf8 .\firmware\tools\ppg_link.py status --port COM5
python -X utf8 .\firmware\tools\ppg_link.py stop --port COM5
python -X utf8 .\firmware\tools\ppg_link.py validate --in 'C:\수집경로\rx.bin'
```

3. COM5는 예시다. 기본 펌웨어의 INFO에서는 프로파일 비트가 0이고, CONFIG 조회는 NOT_READY가 정상이다. UART에 ASCII 로그는 섞지 않는다. 같은 포트는 프로그램 하나만 연다.

## 상태·통계·워치독의 구현 기준

1. 부팅은 IDLE·설정 무효 상태다. 센서가 없어도 UART 조회는 유지하며 최근 I²C 오류를 표시한다. ERROR에서 STOP 후 IDLE로 복귀하면 다음 SET_CONFIG에서 전원과 PART_ID부터 다시 확인한다.
2. `data_created`는 **생성한 DATA 패킷 수**이며, 큐 포화로 폐기한 패킷도 포함한다. DATA 생성 때 순번을 먼저 증가시켜 폐기를 PC의 순번 차이로도 알 수 있게 한다. `tx_dropped_items`와 FIFO 손실은 **3바이트 FIFO 항목 수**다. 타임스탬프 항목도 포함한다.
3. STATUS의 생성·손실·I²C·재시작·최대 점유 통계는 CLEAR_STATS까지 누적한다. STOPPED의 패킷·손실·폐기는 해당 세션 범위다. 마지막 DATA 순번은 UART TC 완료 기준이다. 센서 OVF=127 또는 복구로 정확한 손실을 모르면 손실 하한 플래그를 유지한다. 32비트 통계는 최댓값에서 포화한다.
4. IDLE과 ERROR도 정상 대기 상태이므로 메인 루프가 진행하면 IWDG를 갱신한다. I²C 호출 내부에서는 갱신하지 않는다. UART가 100ms 넘게 고착되면 센서를 끄고 갱신을 중단해 재부팅한다. IWDG는 명목 약 2초이며 실제 LSI 오차가 있다. 500ms 정지 상한을 넘는 송신 고착도 같은 재부팅 경로를 사용하므로 STOPPED를 받지 못한 PC는 정지 미확인으로 남겨야 한다.
5. I²C 복구는 SCL 해제를 확인한 open-drain 최대 9클록과 STOP을 사용한다. 복구 전 이전 epoch의 확보 DATA를 배출한다. 복구 실패 시 설정을 무효화하고 센서를 끈 뒤 FATAL을 보낸다. MCU 재부팅 이후 세션 연속성은 보장하지 않는다.

## v0.4 초안과 이번 구현의 차이

| 항목 | 초기 구현과 이유 |
|---|---|
| CRC | 검증 가능한 소프트웨어 기준 구현이다. 하드웨어 CRC 가속은 동일 벡터·실물 대조 후 적용한다. |
| FIFO 링 | 별도 768바이트 원시 링을 두지 않고 96바이트 스택 임시영역에서 4개 DATA 큐로 바로 인코딩한다. DMA 중인 슬롯은 덮어쓰지 않는다. |
| I²C 속도 | 400kHz 상한 아래 여유를 둔 TIMINGR=0x10951B1F를 사용한다. 실제 SCL·상승시간은 측정해야 한다. |
| I²C 비동기성 | RX DMA를 사용하되 메인에서 유한 시간 대기한다. UART TX DMA·UART RX IRQ는 계속 동작한다. |
| 허용 프로파일 | 실물 허용 전류 미확정으로 기본값은 모두 비활성이다. 레지스터 코드 범위와 실물 검증 여부를 구분한다. |
| 센서 보정 | XNL 추가 자체 보정과 picket-fence 처리 알고리즘은 미구현이다. 광학 품질·정확도 검증 완료로 해석하지 않는다. |
| 정지 고착 | DMA 프레임을 중간에 자르지 않는다. 송신 고착은 센서 OFF·IWDG 재기동으로 끝나며 정상 STOPPED 완료와 구분한다. |

## 모의시험과 실물 시험

1. 호스트용 GCC·Clang·TCC 중 하나와 Python으로 시험한다. ARM GCC가 만든 실행 파일은 PC에서 실행할 수 없다.

```powershell
& .\firmware\scripts\test.ps1 -CCompiler 'C:\호스트컴파일러경로\tcc.exe' -Python 'C:\Python경로\python.exe'
```

2. 코덱 시험은 알려진 CRC, 최대 프레임, 0x00, 모든 절단·1비트 변조, 예약값·방향 오류, 순번 순환을 검사한다. 센서 시험은 모의 레지스터로 기본 차단·설정 적용·읽기 실패·FIFO·재기동을 검사한다.
3. 앱 시험은 STARTED/STOPPED 경계, 중복 요청, 설정 변경 거절, epoch 복구, 큐 포화, UART 고착·워치독을 검사한다. 4700.16 FIFO 항목/s와 STATUS 1Hz를 10분 분량으로 모의 실행해 손실·순번을 확인한다. **CPU·I²C 지연·클럭 오차가 없는 소프트웨어 모형이며 실물 10분 수집 시험을 대신하지 않는다.**
4. 다음 실물 단계는 SWD 전원·연결 확인 → 초기 펌웨어 기록 → UART 실측·PING/INFO/STATUS → 센서 ID·I²C 파형 확인 → LED 전류 상한 검증 → 프로파일 개방·기본 수집 → 최대 부하 10분 시험이다. PC 파일 수집 구현이 이 단계에 필요하다. 디스크 쓰기 실패·단절·재연결 시험도 후속 범위다.

상세 실행 결과와 미검증 항목은 [검증 기록](VALIDATION.md)에 기록한다.
