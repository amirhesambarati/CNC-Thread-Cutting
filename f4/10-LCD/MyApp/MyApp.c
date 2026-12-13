#include "main.h"
#include "time.h"
#include "MyApp.h"
#include "Queue.h"
#include "StepperDriver.h"
#include "command_parser.h"
#include "uart_usb_bridge.h"
#include "usart-get-position.h"

extern int position ;

#include "position-controll.h"
#define ENCODER_POLL_PERIOD_US 1000 
static uint32_t last_poll_time = 0;
static int32_t last_encoder_pos = 0;
static uint8_t is_first_run = 1;

void My_App(){

	send_request_position();
	process_uart();
	check_timeout();

}

