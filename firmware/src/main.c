#include "ppg_app.h"
#include "ppg_platform.h"

int main(void)
{
    platform_init();
    ppg_app_init();
    for (;;) {
        ppg_app_step();
        platform_idle();
    }
}
