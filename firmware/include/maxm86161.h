#ifndef PPG_MAXM86161_H
#define PPG_MAXM86161_H

#include <stdbool.h>
#include <stdint.h>

/* probe/apply/recover는 측정을 시작하지 않고 shutdown 상태로 끝난다. */
bool maxm_probe(void);
/* apply의 전제는 probe 성공과 LDO 유지다. 외부에서 LDO를 껐다면 다시 probe한다. */
bool maxm_apply(const uint8_t config[12]);
bool maxm_start(void);
/* 실패 시 폐기량은 UINT32_MAX이며 LDO를 끈다. */
bool maxm_stop(uint32_t *discarded);
/* level은 읽기 직전 점유량, count는 이번에 확보한 완전한 3바이트 항목 수다. */
bool maxm_read_fifo(uint8_t raw[96], uint8_t *count,
                    uint8_t *ovf, uint8_t *level);
bool maxm_recover(const uint8_t config[12]);
uint8_t maxm_profile_mask(void);
bool maxm_config_valid(const uint8_t config[12]);

#endif
