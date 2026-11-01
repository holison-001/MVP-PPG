# 외부 소스 고정 내역

1. ST CMSIS 디바이스: [STMicroelectronics/cmsis-device-c0](https://github.com/STMicroelectronics/cmsis-device-c0/tree/bcc8d94fecb767d1afb53d8c12a8f87ebeb503a2), 커밋 `bcc8d94fecb767d1afb53d8c12a8f87ebeb503a2`.
   `stm32c0/Include`의 헤더 3개, `Source/Templates/system_stm32c0xx.c`, `Source/Templates/gcc/startup_stm32c011xx.s`를 원문 그대로 포함한다. 소스 두 개만 `stm32c0/Source`로 경로를 줄였다. 라이선스는 `stm32c0/LICENSE.md`이다.
2. ARM CMSIS Core: [ARM-software/CMSIS_5](https://github.com/ARM-software/CMSIS_5/tree/2b7495b8535bdcb306dac29b9ded4cfb679d7e5c), 태그 `5.9.0`의 실제 커밋 `2b7495b8535bdcb306dac29b9ded4cfb679d7e5c`.
   `CMSIS/Core/Include`에서 Cortex-M0+의 GCC 빌드에 필요한 헤더 5개만 포함한다. 라이선스는 `cmsis/LICENSE.txt`이다.
3. `SHA256SUMS.json`은 위 외부 파일의 SHA-256 목록이다. `scripts/verify-vendor.ps1`로 네트워크 없이 대조한다. 자동 최신 버전 다운로드는 수행하지 않는다.

# 플랫폼 설정 근거

1. [ST STM32C011 데이터시트 DS13866 Rev 5](https://www.st.com/resource/en/datasheet/stm32c011f6.pdf)의 UFQFPN20 핀 표와 대체 기능 표: PA7 센서 전원, 리맵된 PA9/PA10 USART1 AF1, PB6/PB7 I2C1 AF6, PA13/PA14 SWD 유지.
2. [ST RM0490](https://www.st.com/resource/en/reference_manual/rm0490-stm32c0x1-advanced-armbased-32bit-mcus-stmicroelectronics.pdf)의 RCC, GPIO, SYSCFG, DMA/DMAMUX, I2C, USART, IWDG 레지스터. ST CMSIS의 해당 비트 이름을 사용한다.
3. [ST 공식 DMA 정의](https://github.com/STMicroelectronics/stm32c0xx-hal-driver/blob/master/Inc/stm32c0xx_hal_dma.h)의 DMAMUX 요청 번호는 USART1_TX=51, I2C1_RX=10이다. 드라이버 자체는 HAL에 의존하지 않는다.
4. CPU/APB를 명목 48 MHz로 구성하고 USART1은 APB, 16배 오버샘플링, prescaler 1, BRR=192로 둔다. TX 완료 판정은 DMA 끝에 이어 UART TC까지 확인한다.
5. I2C TIMINGR=`0x10951B1F`는 48 MHz, 아날로그 필터 사용, 디지털 필터 0의 보수적 초기값이다. PRESC=1에서 시간 단위는 41.667 ns, SCLDEL=416.667 ns, SDADEL=208.333 ns, SCLL=1333.333 ns, SCLH=1166.667 ns이다. 최소 내부 동기화 각2사이클과 최소 필터 각50 ns를 더하면 상승/하강시간 0에서 명목 약372.7 kHz다. 클럭을 48.4 MHz에 추가2% 높은49.368 MHz로 보수적으로 가정해도 약382.9 kHz다. DS13866 Rev5 Table61의 필터50~100 ns, 최대300 ns 상승/하강시간을 전제로 한다. 보드의4.7 kΩ 풀업·배선 용량과 실제 상승/하강시간을 측정해 최종 타이밍을 확정해야 한다. 정확히400 kHz라고 보고하지 않는다.
6. 모든 I2C 호출은 총 8 ms 제한을 적용한다. RX는 DMA1 채널2로 진행하되 메인 함수에서 제한 시간 내 완료를 기다린다. 대기 중 USART TX DMA와 RX IRQ는 계속 동작한다. bus clear는 open-drain으로 SCL 해제를 확인하고 최대 9회 클록과 STOP을 생성한다. SCL을 해제할 수 없으면 실패를 반환한다.
7. IWDG는 명목 32 kHz LSI, 분주32, reload1999로 약2초이며 실제 LSI 오차가 있다. 플랫폼 지연/I2C 대기 안에서는 갱신하지 않는다. 정상 IDLE을 포함한 메인 상태 진행 여부는 상위 앱에서 판단한다.
