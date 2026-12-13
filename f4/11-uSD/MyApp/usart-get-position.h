#include "main.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>


void ring_write(uint8_t data);
void send_request_position() ;
void process_uart();
void check_timeout();
int GetPOS();
int Encoder_GetDelta();
void Position_Calculate_RPM_and_Angle(float effective_mechanical_cpr, 
                                      uint32_t sample_interval_ms, 
                                      float *out_rpm, 
                                      float *out_angle);

float Position_GetCalculatedRPM(void);
float Position_GetCalculatedAngle(void);
