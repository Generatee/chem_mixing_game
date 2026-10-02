#ifndef BOARD_H
#define BOARD_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Default RGB module wiring is common-cathode. Set to 1 for common-anode. */
#ifndef BOARD_RGB_COMMON_ANODE
#define BOARD_RGB_COMMON_ANODE 0U
#endif

/* Hardware boundary. This header deliberately knows nothing about Game. */
typedef enum {
    BOARD_BUTTON_NONE = 0,
    BOARD_BUTTON_START,
    BOARD_BUTTON_POUR,
    BOARD_BUTTON_SKILL,
    BOARD_BUTTON_CANCEL
} BoardButtonId;

typedef enum {
    BOARD_BUTTON_EVENT_NONE = 0,
    BOARD_BUTTON_EVENT_PRESS,
    BOARD_BUTTON_EVENT_RELEASE
} BoardButtonEvent;

typedef struct {
    uint32_t timestamp_ms;
    BoardButtonId button_id;
    BoardButtonEvent event;
    uint16_t adc;
    bool adc_valid;
    uint8_t vibration_level;
} BoardSample;

/* Register-level setup on STM32F411RE; host stub returns false. */
bool Board_Init(void);

/* Pop chronological debounced input/timer samples. EXTI timestamps button
 * edges and counts shock pulses; ADC EOC IRQ supplies the latest value; TIM2
 * supplies idle samples and a 0..4 recent shock-pulse level.
 */
bool Board_NextSample(BoardSample *sample);

/* Nonblocking copy into a bounded TX buffer. USART2 TXE IRQ sends the bytes. */
/* Returns false without queuing any bytes if the entire frame will not fit. */
bool Board_TryWrite(const char *data, size_t length);

/* Set board indicators and active-high buzzer output from current game state. */
void Board_SetIndicators(bool playing, bool success, bool failure, bool cue);
void Board_SetBuzzer(bool enabled);
/* RGB PWM duty values are normalized to 0..1000. */
void Board_SetRgb(uint16_t red, uint16_t green, uint16_t blue);

/* Called by the vector-table handlers in Core/Src/stm32f4xx_it.c. */
void Board_EXTI3_IRQHandler(void);
void Board_EXTI4_IRQHandler(void);
void Board_EXTI2_IRQHandler(void);
void Board_EXTI9_5_IRQHandler(void);
void Board_EXTI15_10_IRQHandler(void);
void Board_ADC_IRQHandler(void);
void Board_TIM2_IRQHandler(void);
void Board_USART2_IRQHandler(void);
#endif
