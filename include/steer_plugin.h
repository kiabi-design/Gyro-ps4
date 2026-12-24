#pragma once
#include "gyro.h"

void steer_process(int32_t handle, ScePadData *d); /* instead of gyro_process_sample() */
void steer_idle(void);                             /* steering is switched off */
void steer_calibrate(void);                        /* take the current position as centre */
