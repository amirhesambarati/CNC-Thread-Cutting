//#include "main.h"
//void Stepper_PID_Task(void);

#ifndef POSITION_CONTROLL_H
#define POSITION_CONTROLL_H

#include <stdint.h>

void PositionControl_Init(void);
void PositionControl_SetStepInterval(uint32_t interval_us);
void PositionControl_SetAxis(char axis);

// ???? ???? ????? ????? ?????? ?? ?????
void Stepper_PID_Task(void);

#endif // POSITION_CONTROLL_H
