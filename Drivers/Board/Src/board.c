#include "board.h"

/* The host test build intentionally does not define STM32F411xE. Keeping a
 * small stub here lets the application logic be tested without memory-mapped
 * addresses. CubeIDE defines STM32F411xE and builds the register driver below.
 */
#if defined(STM32F411xE)

#include "stm32f4xx.h"

#define BOARD_CPU_HZ                 16000000UL
#define BOARD_TIMER_TICK_HZ          1000UL
#define BOARD_SAMPLE_PERIOD_MS       10U
#define BOARD_DEBOUNCE_MS            25U
#define BOARD_SHOCK_DEBOUNCE_MS      25U
/* Five 100 ms buckets provide a rolling 500 ms pulse-count window. */
#define BOARD_VIBRATION_BUCKET_MS    100U
#define BOARD_VIBRATION_BUCKETS      5U
#define BOARD_VIBRATION_MAX_LEVEL    4U
#define BOARD_ACTIVE_LOW             1U
#define BOARD_SHOCK_ACTIVE_LOW       0U
#define BOARD_AF_USART2              7U
#define BOARD_AF_TIM3                2U
#define BOARD_RGB_PORT               GPIOC
#define BOARD_RGB_R_PIN              6U /* PC6 / TIM3_CH1 / CN10-4 */
#define BOARD_RGB_G_PIN              7U /* PC7 / TIM3_CH2 / CN10-19 */
#define BOARD_RGB_B_PIN              8U /* PC8 / TIM3_CH3 / CN10-2 */
#define BOARD_RGB_PWM_PRESCALER      15U
#define BOARD_RGB_PWM_PERIOD         1000U
#define BOARD_QUEUE_SIZE             128U
#define BOARD_TX_BUFFER_SIZE         2048U

#define BOARD_LED_BLUE               (1UL << 5U)  /* PA5 */
#define BOARD_LED_RED                (1UL << 6U)  /* PA6 */
#define BOARD_LED_YELLOW             (1UL << 7U)  /* PA7 */
#define BOARD_LED_GREEN              (1UL << 6U)  /* PB6 */
#define BOARD_BUZZER                 (1UL << 3U)  /* PC3 */
#define BOARD_SHOCK                  (1UL << 2U)  /* PC2 */

typedef struct {
    GPIO_TypeDef *port;
    uint32_t pin;
    BoardButtonId id;
} BoardButtonConfig;

static const BoardButtonConfig button_config[4] = {
    { GPIOA, 10U, BOARD_BUTTON_START },
    { GPIOB, 3U, BOARD_BUTTON_POUR },
    { GPIOB, 4U, BOARD_BUTTON_SKILL },
    { GPIOB, 5U, BOARD_BUTTON_CANCEL }
};

/* Serialized interrupt producers feed this ring; main is the consumer. One
 * slot stays empty so head == tail means empty and next(head) == tail means full.
 */
static volatile BoardSample event_queue[BOARD_QUEUE_SIZE];
static volatile uint8_t event_head;
static volatile uint8_t event_tail;
static volatile uint32_t tick_ms;
static volatile uint8_t sample_divider;
static volatile uint16_t adc_value;
static volatile bool adc_valid;
static volatile uint8_t vibration_level;
static volatile uint8_t vibration_buckets[BOARD_VIBRATION_BUCKETS];
static volatile uint8_t vibration_bucket_index;
static volatile uint8_t vibration_tick_divider;
static volatile uint32_t shock_last_edge_ms;
static volatile bool shock_edge_seen;
static volatile uint32_t last_edge_ms[4];
static volatile uint8_t button_level;
static volatile bool edge_seen[4];
static volatile bool queue_overflow;
static volatile uint8_t tx_buffer[BOARD_TX_BUFFER_SIZE];
static volatile uint16_t tx_head;
static volatile uint16_t tx_tail;
static volatile bool board_ready;

static uint32_t enter_critical(void)
{
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    return primask;
}

static void leave_critical(uint32_t primask)
{
    if (primask == 0U) {
        __enable_irq();
    }
}

static uint8_t queue_next(uint8_t index)
{
    /* BOARD_QUEUE_SIZE is a power of two, so wrapping is a cheap bit mask. */
    return (uint8_t)((((uint32_t)index) + 1U) & (BOARD_QUEUE_SIZE - 1U));
}

static bool queue_push(uint32_t timestamp, BoardButtonId id,
    BoardButtonEvent event)
{
    uint8_t next;
    uint32_t primask = enter_critical();
    bool pushed = false;

    next = queue_next(event_head);
    if (next != event_tail) {
        /* Snapshot all inputs with the event so Application sees one coherent
         * time-ordered sample instead of reading peripheral state in the ISR.
         */
        event_queue[event_head].timestamp_ms = timestamp;
        event_queue[event_head].button_id = id;
        event_queue[event_head].event = event;
        event_queue[event_head].adc = adc_value;
        event_queue[event_head].adc_valid = adc_valid;
        event_queue[event_head].vibration_level = vibration_level;
        event_head = next;
        pushed = true;
    } else {
        /* A normal game loop drains this queue much faster than the 10 ms
         * producer. Preserve the fact that an overflow happened for a debugger
         * rather than silently pretending that no input was lost.
         */
        queue_overflow = true;
    }
    leave_critical(primask);
    return pushed;
}

static void set_mode(GPIO_TypeDef *port, uint32_t pin, uint32_t mode)
{
    /* Each GPIO pin has a two-bit MODER field. */
    uint32_t shift = pin * 2U;
    uint32_t mask = 3UL << shift;
    port->MODER = (port->MODER & ~mask) | ((mode & 3UL) << shift);
}

static void set_pull(GPIO_TypeDef *port, uint32_t pin, uint32_t pull)
{
    /* PUPDR encoding: 00 none, 01 pull-up, 10 pull-down. */
    uint32_t shift = pin * 2U;
    uint32_t mask = 3UL << shift;
    port->PUPDR = (port->PUPDR & ~mask) | ((pull & 3UL) << shift);
}

static void configure_output(GPIO_TypeDef *port, uint32_t pin)
{
    uint32_t bit = 1UL << pin;
    set_mode(port, pin, 1U);
    port->OTYPER &= ~bit;
    port->OSPEEDR &= ~(3UL << (pin * 2U));
    set_pull(port, pin, 0U);
    port->BSRR = bit << 16U;
}

static void configure_input_pullup(GPIO_TypeDef *port, uint32_t pin)
{
    set_mode(port, pin, 0U);
    set_pull(port, pin, 1U);
}

static void configure_input_pulldown(GPIO_TypeDef *port, uint32_t pin)
{
    set_mode(port, pin, 0U);
    set_pull(port, pin, 2U);
}

static void configure_alternate(GPIO_TypeDef *port, uint32_t pin,
    uint32_t alternate)
{
    uint32_t shift = (pin & 7U) * 4U;
    uint32_t mask = 15UL << shift;
    set_mode(port, pin, 2U);
    port->OTYPER &= ~(1UL << pin);
    port->OSPEEDR = (port->OSPEEDR & ~(3UL << (pin * 2U)))
        | (2UL << (pin * 2U));
    set_pull(port, pin, 0U);
    port->AFR[pin >> 3U] = (port->AFR[pin >> 3U] & ~mask)
        | ((alternate & 15UL) << shift);
}

static void configure_analog(GPIO_TypeDef *port, uint32_t pin)
{
    set_mode(port, pin, 3U);
    set_pull(port, pin, 0U);
}

static void configure_exti_line(uint32_t line, uint32_t port_code)
{
    uint32_t register_index = line >> 2U;
    uint32_t shift = (line & 3U) * 4U;
    uint32_t mask = 15UL << shift;
    uint32_t line_mask = 1UL << line;

    /* Route this EXTI number to the selected GPIO port, enable both edges,
     * then clear any stale pending flag (PR is write-one-to-clear).
     */
    SYSCFG->EXTICR[register_index] =
        (SYSCFG->EXTICR[register_index] & ~mask)
        | ((port_code & 15UL) << shift);
    EXTI->RTSR |= line_mask;
    EXTI->FTSR |= line_mask;
    EXTI->IMR |= line_mask;
    EXTI->PR = line_mask;
}

static void configure_gpio(void)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN | RCC_AHB1ENR_GPIOBEN
        | RCC_AHB1ENR_GPIOCEN;
    (void)RCC->AHB1ENR;

    /* PB3 is also the optional SWO pin. The game uses it as a button, so
     * disable trace output at both the STM32 debug block and the Cortex-M
     * trace units; keep the debugger connected through SWD PA13/PA14.
     */
    DBGMCU->CR &= ~(DBGMCU_CR_TRACE_IOEN | DBGMCU_CR_TRACE_MODE);
    CoreDebug->DEMCR &= ~CoreDebug_DEMCR_TRCENA_Msk;
    ITM->TCR = 0U;
    ITM->TER = 0U;
    TPI->SPPR = 0U;

    configure_output(GPIOA, 5U);
    configure_output(GPIOA, 6U);
    configure_output(GPIOA, 7U);
    configure_output(GPIOB, 6U);
    configure_output(GPIOC, 3U);

    configure_input_pullup(GPIOA, 10U);
    configure_input_pullup(GPIOB, 3U);
    configure_input_pullup(GPIOB, 4U);
    configure_input_pullup(GPIOB, 5U);
#if BOARD_SHOCK_ACTIVE_LOW == 1U
    configure_input_pullup(GPIOC, 2U);
#else
    /* Default HW-513 variant idles low and pulses high; change the macro above
     * and use a pull-up if the fitted module has the opposite polarity.
     */
    configure_input_pulldown(GPIOC, 2U);
#endif

    /* The training shield potentiometer is PA4 = ADC1_IN4. Analog mode is
     * MODER=11 and disables the digital input buffer and pull resistors.
     */
    configure_analog(GPIOA, 4U);

    /* USART2 is the Nucleo ST-LINK virtual COM connection: PA2 TX, PA3 RX. */
    configure_alternate(GPIOA, 2U, BOARD_AF_USART2);
    configure_alternate(GPIOA, 3U, BOARD_AF_USART2);
}

static uint32_t rgb_compare(uint16_t duty)
{
    uint32_t clamped = (duty > BOARD_RGB_PWM_PERIOD)
        ? BOARD_RGB_PWM_PERIOD : (uint32_t)duty;
#if BOARD_RGB_COMMON_ANODE == 1U
    return BOARD_RGB_PWM_PERIOD - clamped;
#else
    return clamped;
#endif
}

static void configure_rgb_pwm(void)
{
    RCC->APB1ENR |= RCC_APB1ENR_TIM3EN;
    (void)RCC->APB1ENR;
    configure_alternate(BOARD_RGB_PORT, BOARD_RGB_R_PIN, BOARD_AF_TIM3);
    configure_alternate(BOARD_RGB_PORT, BOARD_RGB_G_PIN, BOARD_AF_TIM3);
    configure_alternate(BOARD_RGB_PORT, BOARD_RGB_B_PIN, BOARD_AF_TIM3);

    TIM3->CR1 = 0U;
    /* 16 MHz / (15 + 1) / (999 + 1) = 1 kHz; CCR spans 0..1000. */
    TIM3->PSC = BOARD_RGB_PWM_PRESCALER;
    TIM3->ARR = BOARD_RGB_PWM_PERIOD - 1U;
    TIM3->CNT = 0U;
    TIM3->CCMR1 = (6UL << TIM_CCMR1_OC1M_Pos) | TIM_CCMR1_OC1PE
        | (6UL << TIM_CCMR1_OC2M_Pos) | TIM_CCMR1_OC2PE;
    TIM3->CCMR2 = (6UL << TIM_CCMR2_OC3M_Pos) | TIM_CCMR2_OC3PE;
    TIM3->CCER = TIM_CCER_CC1E | TIM_CCER_CC2E | TIM_CCER_CC3E;
    TIM3->CCR1 = rgb_compare(0U);
    TIM3->CCR2 = rgb_compare(0U);
    TIM3->CCR3 = rgb_compare(0U);
    TIM3->EGR = TIM_EGR_UG;
    TIM3->SR = 0U;
    TIM3->CR1 = TIM_CR1_ARPE | TIM_CR1_CEN;
}

static void configure_adc(void)
{
    RCC->APB2ENR |= RCC_APB2ENR_ADC1EN;
    (void)RCC->APB2ENR;

    /* EOC interrupt delivers each conversion; TIM2 starts conversions later. */
    ADC1->CR1 = ADC_CR1_EOCIE;
    ADC1->CR2 = 0U;
    ADC1->SMPR2 = (ADC1->SMPR2 & ~ADC_SMPR2_SMP4)
        | (7UL << ADC_SMPR2_SMP4_Pos);
    /* L=0 means one conversion; SQ1=4 selects PA4/ADC1_IN4. */
    ADC1->SQR1 = ADC1->SQR1 & ~ADC_SQR1_L;
    ADC1->SQR3 = (ADC1->SQR3 & ~ADC_SQR3_SQ1) | 4UL;
    ADC1_COMMON->CCR = (ADC1_COMMON->CCR & ~ADC_CCR_ADCPRE)
        | ADC_CCR_ADCPRE_0; /* PCLK2/4 = 4 MHz at the 16 MHz default clock. */
    ADC1->CR2 = ADC_CR2_EOCS | ADC_CR2_ADON;

    NVIC_SetPriority(ADC_IRQn, 6U);
    NVIC_EnableIRQ(ADC_IRQn);
}

static void configure_timer(void)
{
    RCC->APB1ENR |= RCC_APB1ENR_TIM2EN;
    (void)RCC->APB1ENR;

    TIM2->CR1 = 0U;
    /* Keep ARR nonzero: STM32 timers block the counter when ARR is null.
     * With the default 16 MHz HSI, ARR=15999 gives a 1 ms update period.
     */
    TIM2->PSC = 0U;
    TIM2->ARR = (BOARD_CPU_HZ / BOARD_TIMER_TICK_HZ) - 1UL;
    TIM2->CNT = 0U;
    TIM2->EGR = TIM_EGR_UG;
    TIM2->SR = 0U;
    TIM2->DIER = TIM_DIER_UIE;
    TIM2->CR1 = TIM_CR1_CEN;

    NVIC_SetPriority(TIM2_IRQn, 4U);
    NVIC_EnableIRQ(TIM2_IRQn);
}

static void configure_exti(void)
{
    RCC->APB2ENR |= RCC_APB2ENR_SYSCFGEN;
    (void)RCC->APB2ENR;

    /* EXTI line 2 comes from PC2; lines 3/4/5 from PB3/PB4/PB5;
     * line 10 comes from PA10. */
    configure_exti_line(2U, 2U);
    configure_exti_line(3U, 1U);
    configure_exti_line(4U, 1U);
    configure_exti_line(5U, 1U);
    configure_exti_line(10U, 0U);

    /* EXTI2 runs above TIM2 because both touch the shock pulse buckets; this
     * prevents the timer's 100 ms rotation from interrupting an edge update.
     */
    NVIC_SetPriority(EXTI2_IRQn, 3U);
    NVIC_SetPriority(EXTI3_IRQn, 5U);
    NVIC_SetPriority(EXTI4_IRQn, 5U);
    NVIC_SetPriority(EXTI9_5_IRQn, 5U);
    NVIC_SetPriority(EXTI15_10_IRQn, 5U);
    NVIC_EnableIRQ(EXTI2_IRQn);
    NVIC_EnableIRQ(EXTI3_IRQn);
    NVIC_EnableIRQ(EXTI4_IRQn);
    NVIC_EnableIRQ(EXTI9_5_IRQn);
    NVIC_EnableIRQ(EXTI15_10_IRQn);
}

static void configure_uart(void)
{
    RCC->APB1ENR |= RCC_APB1ENR_USART2EN;
    (void)RCC->APB1ENR;

    USART2->CR1 = 0U;
    USART2->CR2 = 0U;
    USART2->CR3 = 0U;
    /* At 16 MHz, 8 + 11/16 gives 115200 baud with oversampling by 16. */
    USART2->BRR = 0x08BUL;
    USART2->CR1 = USART_CR1_TE | USART_CR1_UE;

    NVIC_SetPriority(USART2_IRQn, 7U);
    NVIC_EnableIRQ(USART2_IRQn);
}

static uint32_t button_index(BoardButtonId id)
{
    uint32_t index = 0U;
    switch (id) {
    case BOARD_BUTTON_START: index = 0U; break;
    case BOARD_BUTTON_POUR: index = 1U; break;
    case BOARD_BUTTON_SKILL: index = 2U; break;
    case BOARD_BUTTON_CANCEL: index = 3U; break;
    default: index = 0U; break;
    }
    return index;
}

static BoardButtonId button_for_line(uint32_t line)
{
    BoardButtonId id = BOARD_BUTTON_NONE;
    if (line == 3U) { id = BOARD_BUTTON_POUR; }
    else if (line == 4U) { id = BOARD_BUTTON_SKILL; }
    else if (line == 5U) { id = BOARD_BUTTON_CANCEL; }
    else if (line == 10U) { id = BOARD_BUTTON_START; }
    return id;
}

static void process_button_line(uint32_t line)
{
    BoardButtonId id = button_for_line(line);
    uint32_t index;
    GPIO_TypeDef *port;
    uint32_t pin;
    bool high;
    bool pressed;
    uint32_t now;
    uint32_t delta;

    if (id == BOARD_BUTTON_NONE) { return; }
    index = button_index(id);
    port = button_config[index].port;
    pin = button_config[index].pin;
    /* Read the current level (both edges trigger EXTI), convert the board's
     * active-low buttons to logical pressed/released, then reject bounce.
     */
    high = (port->IDR & (1UL << pin)) != 0U;
#if BOARD_ACTIVE_LOW == 1U
    pressed = !high;
#else
    pressed = high;
#endif
    now = tick_ms;
    delta = now - last_edge_ms[index];
    if (edge_seen[index] && (delta < BOARD_DEBOUNCE_MS)) { return; }
    if ((((button_level >> index) & 1U) != 0U) == pressed) { return; }

    if (pressed) { button_level |= (uint8_t)(1U << index); }
    else { button_level &= (uint8_t)~(1U << index); }
    last_edge_ms[index] = now;
    edge_seen[index] = true;
    (void)queue_push(now, id, pressed ? BOARD_BUTTON_EVENT_PRESS
        : BOARD_BUTTON_EVENT_RELEASE);
}

static void process_exti(uint32_t mask)
{
    uint32_t pending = EXTI->PR & mask;
    /* PR flags are cleared by writing one to each pending bit. */
    EXTI->PR = pending;
    if ((pending & (1UL << 2U)) != 0U) {
        bool high = (GPIOC->IDR & BOARD_SHOCK) != 0U;
        bool active;
        uint32_t now = tick_ms;
        uint32_t elapsed = now - shock_last_edge_ms;
#if BOARD_SHOCK_ACTIVE_LOW == 1U
        active = !high;
#else
        active = high;
#endif
        /* Count only the active transition; both edges are configured so the
         * short mechanical pulse is caught without polling PC2 in main.
         */
        if (active && ((!shock_edge_seen)
                || (elapsed >= BOARD_SHOCK_DEBOUNCE_MS))) {
            uint8_t count = vibration_buckets[vibration_bucket_index];
            if (count < UINT8_MAX) {
                vibration_buckets[vibration_bucket_index] = (uint8_t)(count + 1U);
            }
            shock_last_edge_ms = now;
            shock_edge_seen = true;
        }
    }
    if ((pending & (1UL << 3U)) != 0U) { process_button_line(3U); }
    if ((pending & (1UL << 4U)) != 0U) { process_button_line(4U); }
    if ((pending & (1UL << 5U)) != 0U) { process_button_line(5U); }
    if ((pending & (1UL << 10U)) != 0U) { process_button_line(10U); }
}

bool Board_Init(void)
{
    uint32_t i;
    /* Initialize shared state and peripherals with interrupts masked. */
    uint32_t primask = enter_critical();
    event_head = 0U;
    event_tail = 0U;
    tick_ms = 0U;
    sample_divider = 0U;
    adc_value = 0U;
    adc_valid = false;
    vibration_level = 0U;
    vibration_bucket_index = 0U;
    vibration_tick_divider = 0U;
    shock_last_edge_ms = 0U;
    shock_edge_seen = false;
    for (i = 0U; i < BOARD_VIBRATION_BUCKETS; ++i) {
        vibration_buckets[i] = 0U;
    }
    button_level = 0U;
    queue_overflow = false;
    tx_head = 0U;
    tx_tail = 0U;
    board_ready = false;
    configure_gpio();
    for (i = 0U; i < 4U; ++i) {
        uint32_t bit = 1UL << button_config[i].pin;
        bool high = (button_config[i].port->IDR & bit) != 0U;
#if BOARD_ACTIVE_LOW == 1U
        bool pressed = !high;
#else
        bool pressed = high;
#endif
        if (pressed) { button_level |= (uint8_t)(1U << i); }
        last_edge_ms[i] = 0U;
        /* The first edge after boot is accepted immediately; subsequent
         * edges are subject to the debounce interval. */
        edge_seen[i] = false;
    }
    configure_adc();
    configure_exti();
    configure_timer();
    configure_rgb_pwm();
    configure_uart();
    board_ready = true;
    leave_critical(primask);
    Board_SetIndicators(false, false, false, false);
    Board_SetBuzzer(false);
    Board_SetRgb(0U, 0U, 0U);
    return true;
}

bool Board_NextSample(BoardSample *sample)
{
    uint32_t primask;
    if ((!board_ready) || (sample == NULL)) { return false; }
    /* Main is the queue consumer; protect the multi-field copy from an ISR
     * advancing the producer index partway through the sample.
     */
    primask = enter_critical();
    if (event_tail == event_head) {
        leave_critical(primask);
        return false;
    }
    sample->timestamp_ms = event_queue[event_tail].timestamp_ms;
    sample->button_id = event_queue[event_tail].button_id;
    sample->event = event_queue[event_tail].event;
    sample->adc = event_queue[event_tail].adc;
    sample->adc_valid = event_queue[event_tail].adc_valid;
    sample->vibration_level = event_queue[event_tail].vibration_level;
    event_tail = queue_next(event_tail);
    leave_critical(primask);
    return true;
}

static uint16_t tx_next(uint16_t index)
{
    ++index;
    if (index >= BOARD_TX_BUFFER_SIZE) { index = 0U; }
    return index;
}

bool Board_TryWrite(const char *data, size_t length)
{
    uint16_t free_count;
    uint16_t index;
    size_t i;
    uint32_t primask;
    if ((!board_ready) || (data == NULL)) { return false; }
    if (length == 0U) { return true; }
    /* Copy the caller's frame into a bounded ring; TXE IRQ owns draining it,
     * so this function never waits for serial transmission to finish.
     */
    primask = enter_critical();
    if (tx_head >= tx_tail) {
        free_count = (uint16_t)((BOARD_TX_BUFFER_SIZE - 1U)
            - (tx_head - tx_tail));
    } else {
        free_count = (uint16_t)(tx_tail - tx_head - 1U);
    }
    if (length > (size_t)free_count) {
        leave_critical(primask);
        return false;
    }
    index = tx_head;
    for (i = 0U; i < length; ++i) {
        tx_buffer[index] = (uint8_t)data[i];
        index = tx_next(index);
    }
    tx_head = index;
    USART2->CR1 |= USART_CR1_TXEIE;
    leave_critical(primask);
    return true;
}

void Board_SetIndicators(bool playing, bool success, bool failure, bool cue)
{
    uint32_t set_a = 0U;
    uint32_t reset_a = 0U;
    uint32_t set_b = 0U;
    uint32_t reset_b = 0U;
    /* Build one BSRR write per port so each LED update is an atomic set/reset. */
    if (playing) { set_a |= BOARD_LED_BLUE; }
    else { reset_a |= BOARD_LED_BLUE; }
    if (failure || queue_overflow) { set_a |= BOARD_LED_RED; }
    else { reset_a |= BOARD_LED_RED; }
    if (cue) { set_a |= BOARD_LED_YELLOW; }
    else { reset_a |= BOARD_LED_YELLOW; }
    if (success) { set_b |= BOARD_LED_GREEN; }
    else { reset_b |= BOARD_LED_GREEN; }
    GPIOA->BSRR = set_a | (reset_a << 16U);
    GPIOB->BSRR = set_b | (reset_b << 16U);
}

void Board_SetBuzzer(bool enabled)
{
    GPIOC->BSRR = enabled ? BOARD_BUZZER : (BOARD_BUZZER << 16U);
}

void Board_SetRgb(uint16_t red, uint16_t green, uint16_t blue)
{
    TIM3->CCR1 = rgb_compare(red);
    TIM3->CCR2 = rgb_compare(green);
    TIM3->CCR3 = rgb_compare(blue);
}

void Board_EXTI2_IRQHandler(void) { process_exti(1UL << 2U); }
void Board_EXTI3_IRQHandler(void) { process_exti(1UL << 3U); }
void Board_EXTI4_IRQHandler(void) { process_exti(1UL << 4U); }
void Board_EXTI9_5_IRQHandler(void) { process_exti(1UL << 5U); }
void Board_EXTI15_10_IRQHandler(void) { process_exti(1UL << 10U); }

void Board_ADC_IRQHandler(void)
{
    if ((ADC1->SR & ADC_SR_EOC) != 0U) {
        adc_value = (uint16_t)(ADC1->DR & ADC_DR_DATA);
        adc_valid = true;
        ADC1->SR &= ~ADC_SR_EOC;
    }
}

void Board_TIM2_IRQHandler(void)
{
    if ((TIM2->SR & TIM_SR_UIF) != 0U) {
        TIM2->SR &= ~TIM_SR_UIF;
        ++tick_ms;
        ++vibration_tick_divider;
        if (vibration_tick_divider >= BOARD_VIBRATION_BUCKET_MS) {
            uint16_t total = 0U;
            uint32_t i;
            vibration_tick_divider = 0U;
            /* Move the 500 ms window forward by one bucket and discard the
             * oldest 100 ms of pulse counts before recalculating its level.
             */
            ++vibration_bucket_index;
            if (vibration_bucket_index >= BOARD_VIBRATION_BUCKETS) {
                vibration_bucket_index = 0U;
            }
            vibration_buckets[vibration_bucket_index] = 0U;
            for (i = 0U; i < BOARD_VIBRATION_BUCKETS; ++i) {
                total = (uint16_t)(total + vibration_buckets[i]);
            }
            vibration_level = (total > BOARD_VIBRATION_MAX_LEVEL)
                ? BOARD_VIBRATION_MAX_LEVEL : (uint8_t)total;
        }
        ++sample_divider;
        if (sample_divider >= BOARD_SAMPLE_PERIOD_MS) {
            sample_divider = 0U;
            /* The ADC is started by the timer, while EOC is consumed only in
             * ADC_IRQHandler. This is interrupt-driven and never polls EOC.
             */
            ADC1->CR2 |= ADC_CR2_SWSTART;
            (void)queue_push(tick_ms, BOARD_BUTTON_NONE,
                BOARD_BUTTON_EVENT_NONE);
        }
    }
}

void Board_USART2_IRQHandler(void)
{
    if (((USART2->SR & USART_SR_TXE) != 0U)
        && ((USART2->CR1 & USART_CR1_TXEIE) != 0U)) {
        /* USART is ready for one byte: send it, or stop TX interrupts when the
         * queue is empty so the CPU is not interrupted needlessly.
         */
        if (tx_tail != tx_head) {
            USART2->DR = tx_buffer[tx_tail];
            tx_tail = tx_next(tx_tail);
        } else {
            USART2->CR1 &= ~USART_CR1_TXEIE;
        }
    }
}

#else

bool Board_Init(void) { return false; }
bool Board_NextSample(BoardSample *sample)
{
    (void)sample;
    return false;
}
bool Board_TryWrite(const char *data, size_t length)
{
    (void)data;
    (void)length;
    return false;
}
void Board_SetIndicators(bool playing, bool success, bool failure, bool cue)
{
    (void)playing;
    (void)success;
    (void)failure;
    (void)cue;
}
void Board_SetBuzzer(bool enabled) { (void)enabled; }
void Board_SetRgb(uint16_t red, uint16_t green, uint16_t blue)
{
    (void)red;
    (void)green;
    (void)blue;
}

#endif
