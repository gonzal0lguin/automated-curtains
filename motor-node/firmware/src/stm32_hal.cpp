#include "stm32_hal.h"

#include <Wire.h>
#include <string.h>

#include "board_pins.h"

// ------------------------------------------------------------------ clock

static bool s_hse = false;

// HSE 8 MHz -> PLL 64 MHz (HSE bypass on the Nucleo, fed by the ST-LINK MCO),
// falling back to HSI16 -> 64 MHz if the HSE doesn't start. USB from HSI48
// trimmed by the CRS against the USB SOF. FDCAN kernel clock = PCLK = 64 MHz.
extern "C" void SystemClock_Config(void) {
    RCC_OscInitTypeDef osc = {};
    RCC_ClkInitTypeDef clk = {};
    RCC_PeriphCLKInitTypeDef per = {};

    HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE1);

    osc.OscillatorType = RCC_OSCILLATORTYPE_HSE | RCC_OSCILLATORTYPE_HSI | RCC_OSCILLATORTYPE_HSI48;
#if defined(BOARD_NUCLEO)
    osc.HSEState = RCC_HSE_BYPASS;
#else
    osc.HSEState = RCC_HSE_ON;
#endif
    osc.HSIState = RCC_HSI_ON;
    osc.HSIDiv = RCC_HSI_DIV1;
    osc.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
    osc.HSI48State = RCC_HSI48_ON;
    osc.PLL.PLLState = RCC_PLL_ON;
    osc.PLL.PLLSource = RCC_PLLSOURCE_HSE;
    osc.PLL.PLLM = RCC_PLLM_DIV1;
    osc.PLL.PLLN = 16;  // 8 MHz * 16 = 128 MHz VCO
    osc.PLL.PLLP = RCC_PLLP_DIV2;
    osc.PLL.PLLQ = RCC_PLLQ_DIV2;
    osc.PLL.PLLR = RCC_PLLR_DIV2;  // 64 MHz
    s_hse = HAL_RCC_OscConfig(&osc) == HAL_OK;
    if (!s_hse) {
        osc.OscillatorType = RCC_OSCILLATORTYPE_HSE | RCC_OSCILLATORTYPE_HSI | RCC_OSCILLATORTYPE_HSI48;
        osc.HSEState = RCC_HSE_OFF;
        osc.PLL.PLLSource = RCC_PLLSOURCE_HSI;
        osc.PLL.PLLN = 8;  // 16 MHz * 8 = 128 MHz VCO
        if (HAL_RCC_OscConfig(&osc) != HAL_OK) Error_Handler();
    }

    clk.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1;
    clk.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    clk.AHBCLKDivider = RCC_SYSCLK_DIV1;
    clk.APB1CLKDivider = RCC_HCLK_DIV1;
    if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_2) != HAL_OK) Error_Handler();

    per.PeriphClockSelection = RCC_PERIPHCLK_FDCAN | RCC_PERIPHCLK_USB;
    per.FdcanClockSelection = RCC_FDCANCLKSOURCE_PCLK1;
    per.UsbClockSelection = RCC_USBCLKSOURCE_HSI48;
    if (HAL_RCCEx_PeriphCLKConfig(&per) != HAL_OK) Error_Handler();

    __HAL_RCC_CRS_CLK_ENABLE();
    RCC_CRSInitTypeDef crs = {};
    crs.Prescaler = RCC_CRS_SYNC_DIV1;
    crs.Source = RCC_CRS_SYNC_SOURCE_USB;
    crs.Polarity = RCC_CRS_SYNC_POLARITY_RISING;
    crs.ReloadValue = __HAL_RCC_CRS_RELOADVALUE_CALCULATE(48000000, 1000);
    crs.ErrorLimitValue = 34;
    crs.HSI48CalibrationValue = 64;
    HAL_RCCEx_CRSConfig(&crs);
}

namespace stm32 {

bool hseRunning() { return s_hse; }

// ------------------------------------------------------------------ bootloader

static constexpr uint32_t BOOTLOADER_MAGIC = 0xB007DF00u;
static constexpr uint32_t SYSTEM_MEMORY = 0x1FFF0000u;  // STM32G0B1 ROM bootloader (AN2606)

void checkBootloaderRequest() {
    RCC->APBENR1 |= RCC_APBENR1_PWREN | RCC_APBENR1_RTCAPBEN;
    (void)RCC->APBENR1;
    if (TAMP->BKP0R != BOOTLOADER_MAGIC) return;
    PWR->CR1 |= PWR_CR1_DBP;
    TAMP->BKP0R = 0;
    RCC->APBENR2 |= RCC_APBENR2_SYSCFGEN;
    (void)RCC->APBENR2;
    SYSCFG->CFGR1 = (SYSCFG->CFGR1 & ~SYSCFG_CFGR1_MEM_MODE) | SYSCFG_CFGR1_MEM_MODE_0;  // system flash at 0
    const uint32_t sp = *(volatile uint32_t*)SYSTEM_MEMORY;
    const uint32_t pc = *(volatile uint32_t*)(SYSTEM_MEMORY + 4);
    __set_MSP(sp);
    ((void (*)(void))pc)();
    while (true) {}
}

// Runs from __libc_init_array, before main() configures clocks or peripherals.
__attribute__((constructor(101))) static void earlyBoot() { checkBootloaderRequest(); }

// ------------------------------------------------------------------ board

static void adcInit() {
    RCC->APBENR2 |= RCC_APBENR2_ADCEN;
    (void)RCC->APBENR2;
    ADC1->CR = 0;
    ADC1->CFGR2 = 1u << ADC_CFGR2_CKMODE_Pos;  // PCLK / 2 = 32 MHz, synchronous
    ADC1->CR = ADC_CR_ADVREGEN;
    delayMicroseconds(25);                       // t_ADCVREG_STUP
    ADC1->CR |= ADC_CR_ADCAL;
    while (ADC1->CR & ADC_CR_ADCAL) {}
    ADC1->CFGR1 = 0;                             // 12 bit, right aligned, single conversion
    ADC1->SMPR = 7u << ADC_SMPR_SMP1_Pos;        // 160.5 cycles: high-impedance dividers
    ADC1->ISR = ADC_ISR_ADRDY;
    ADC1->CR |= ADC_CR_ADEN;
    while (!(ADC1->ISR & ADC_ISR_ADRDY)) {}
}

static uint16_t adcRead(uint8_t channel) {
    ADC1->ISR = ADC_ISR_CCRDY;
    ADC1->CHSELR = 1u << channel;
    while (!(ADC1->ISR & ADC_ISR_CCRDY)) {}
    ADC1->ISR = ADC_ISR_EOC | ADC_ISR_EOS;
    ADC1->CR |= ADC_CR_ADSTART;
    while (!(ADC1->ISR & ADC_ISR_EOC)) {}
    return (uint16_t)ADC1->DR;
}

void boardInit() {
    pinMode(pins::EN_N, OUTPUT);
    digitalWrite(pins::EN_N, HIGH);  // driver off until armed
    pinMode(pins::STEP, OUTPUT);
    digitalWrite(pins::STEP, LOW);
    pinMode(pins::DIR, OUTPUT);
    digitalWrite(pins::DIR, LOW);
    pinMode(pins::DIAG, INPUT);
    pinMode(pins::ENC_OUT, INPUT);
    pinMode(pins::INDEX, INPUT);
    pinMode(pins::ENC_DIR, OUTPUT);
    digitalWrite(pins::ENC_DIR, LOW);
    pinMode(pins::CAN_S, OUTPUT);
    digitalWrite(pins::CAN_S, LOW);  // transceiver on
    pinMode(pins::ID0, INPUT_PULLUP);
    pinMode(pins::ID1, INPUT_PULLUP);
    pinMode(pins::LED_STATUS, OUTPUT);
    pinMode(pins::LED_FAULT, OUTPUT);
    digitalWrite(pins::LED_STATUS, LOW);
    digitalWrite(pins::LED_FAULT, LOW);
    pinMode(pins::VM_SENSE, INPUT_ANALOG);
    pinMode(pins::NTC, INPUT_ANALOG);
    adcInit();
}

// IWDG from LSI (32 kHz) / 64, reload 250: 500 ms. Long enough for a page
// erase (~22 ms) and an I2C timeout, short enough to catch a hung loop.
void startWatchdog() {
    IWDG->KR = 0xCCCC;
    IWDG->KR = 0x5555;
    IWDG->PR = 4;
    IWDG->RLR = 250;
    while (IWDG->SR) {}
    IWDG->KR = 0xAAAA;
}

uint16_t Board::readVmAdc() { return adcRead(pins::VM_ADC_CHANNEL); }
uint16_t Board::readNtcAdc() { return adcRead(pins::NTC_ADC_CHANNEL); }
bool Board::diagPin() { return digitalRead(pins::DIAG) == HIGH; }
uint8_t Board::idJumpers() {
    return (uint8_t)((digitalRead(pins::ID0) == LOW ? 1 : 0) | (digitalRead(pins::ID1) == LOW ? 2 : 0));
}
void Board::setLeds(bool status, bool fault) {
    digitalWrite(pins::LED_STATUS, status ? HIGH : LOW);
    digitalWrite(pins::LED_FAULT, fault ? HIGH : LOW);
}
void Board::kickWatchdog() { IWDG->KR = 0xAAAA; }
void Board::reboot(bool bootloader) {
    if (bootloader) {
        RCC->APBENR1 |= RCC_APBENR1_PWREN | RCC_APBENR1_RTCAPBEN;
        (void)RCC->APBENR1;
        PWR->CR1 |= PWR_CR1_DBP;
        TAMP->BKP0R = BOOTLOADER_MAGIC;
    }
    digitalWrite(pins::EN_N, HIGH);
    NVIC_SystemReset();
}
void Board::uid(uint32_t w[3]) {
    w[0] = HAL_GetUIDw0();
    w[1] = HAL_GetUIDw1();
    w[2] = HAL_GetUIDw2();
}

// ------------------------------------------------------------------ CAN

static FDCAN_HandleTypeDef s_can;
static constexpr uint8_t RX_RING = 32;  // power of two
static mcan::Frame s_rx[RX_RING];
static volatile uint8_t s_rxHead = 0, s_rxTail = 0;
static volatile bool s_rxOverflow = false, s_busOffSeen = false;
static uint32_t s_busOffAt = 0;

extern "C" void TIM16_FDCAN_IT0_IRQHandler(void) { HAL_FDCAN_IRQHandler(&s_can); }

extern "C" void HAL_FDCAN_RxFifo0Callback(FDCAN_HandleTypeDef* h, uint32_t) {
    FDCAN_RxHeaderTypeDef hdr;
    uint8_t d[8];
    while (HAL_FDCAN_GetRxFifoFillLevel(h, FDCAN_RX_FIFO0) > 0) {
        if (HAL_FDCAN_GetRxMessage(h, FDCAN_RX_FIFO0, &hdr, d) != HAL_OK) break;
        if (hdr.IdType != FDCAN_STANDARD_ID || hdr.RxFrameType != FDCAN_DATA_FRAME) continue;
        uint8_t next = (uint8_t)((s_rxHead + 1) & (RX_RING - 1));
        if (next == s_rxTail) {
            s_rxOverflow = true;
            continue;
        }
        mcan::Frame& f = s_rx[s_rxHead];
        f.id = (uint16_t)hdr.Identifier;
        uint32_t dlc = hdr.DataLength > 0xF ? hdr.DataLength >> 16 : hdr.DataLength;  // old/new HAL encodings
        f.len = (uint8_t)(dlc > 8 ? 8 : dlc);
        memcpy(f.data, d, 8);
        s_rxHead = next;
    }
}

extern "C" void HAL_FDCAN_RxFifo0MsgLostCallback(FDCAN_HandleTypeDef*) { s_rxOverflow = true; }

extern "C" void HAL_FDCAN_ErrorStatusCallback(FDCAN_HandleTypeDef*, uint32_t its) {
    if (its & FDCAN_IT_BUS_OFF) {
        s_busOffSeen = true;
        s_busOffAt = millis();
    }
}

bool Bus::begin(uint8_t nodeId) {
    __HAL_RCC_FDCAN_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    GPIO_InitTypeDef g = {};
    g.Pin = GPIO_PIN_8 | GPIO_PIN_9;
    g.Mode = GPIO_MODE_AF_PP;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_HIGH;
    g.Alternate = GPIO_AF3_FDCAN1;
    HAL_GPIO_Init(GPIOB, &g);

    s_can.Instance = FDCAN1;
    s_can.Init.ClockDivider = FDCAN_CLOCK_DIV1;
    s_can.Init.FrameFormat = FDCAN_FRAME_CLASSIC;
    s_can.Init.Mode = FDCAN_MODE_NORMAL;
    s_can.Init.AutoRetransmission = ENABLE;
    s_can.Init.TransmitPause = DISABLE;
    s_can.Init.ProtocolException = DISABLE;
    // 64 MHz / 8 = 8 MHz, 1 + 13 + 2 = 16 tq: 500 kbit/s, sample point 87.5 %.
    static_assert(mcan::BITRATE == 500000, "bit timing below is for 500 kbit/s");
    s_can.Init.NominalPrescaler = 8;
    s_can.Init.NominalSyncJumpWidth = 2;
    s_can.Init.NominalTimeSeg1 = 13;
    s_can.Init.NominalTimeSeg2 = 2;
    s_can.Init.DataPrescaler = 1;
    s_can.Init.DataSyncJumpWidth = 1;
    s_can.Init.DataTimeSeg1 = 1;
    s_can.Init.DataTimeSeg2 = 1;
    s_can.Init.StdFiltersNbr = 2;
    s_can.Init.ExtFiltersNbr = 0;
    s_can.Init.TxFifoQueueMode = FDCAN_TX_FIFO_OPERATION;
    if (HAL_FDCAN_Init(&s_can) != HAL_OK) return false;

    // Accept frames whose node field (id bits 0..5) is ours or broadcast.
    FDCAN_FilterTypeDef f = {};
    f.IdType = FDCAN_STANDARD_ID;
    f.FilterType = FDCAN_FILTER_MASK;
    f.FilterConfig = FDCAN_FILTER_TO_RXFIFO0;
    f.FilterIndex = 0;
    f.FilterID1 = nodeId;
    f.FilterID2 = 0x3F;
    if (HAL_FDCAN_ConfigFilter(&s_can, &f) != HAL_OK) return false;
    f.FilterIndex = 1;
    f.FilterID1 = mcan::NODE_BROADCAST;
    if (HAL_FDCAN_ConfigFilter(&s_can, &f) != HAL_OK) return false;
    if (HAL_FDCAN_ConfigGlobalFilter(&s_can, FDCAN_REJECT, FDCAN_REJECT, FDCAN_REJECT_REMOTE, FDCAN_REJECT_REMOTE) !=
        HAL_OK)
        return false;
    if (HAL_FDCAN_ActivateNotification(
            &s_can, FDCAN_IT_RX_FIFO0_NEW_MESSAGE | FDCAN_IT_RX_FIFO0_MESSAGE_LOST | FDCAN_IT_BUS_OFF, 0) != HAL_OK)
        return false;
    HAL_NVIC_SetPriority(TIM16_FDCAN_IT0_IRQn, 2, 0);
    HAL_NVIC_EnableIRQ(TIM16_FDCAN_IT0_IRQn);
    return HAL_FDCAN_Start(&s_can) == HAL_OK;
}

bool Bus::send(const mcan::Frame& f) {
    if (FDCAN1->CCCR & FDCAN_CCCR_INIT) return false;  // bus-off
    if (HAL_FDCAN_GetTxFifoFreeLevel(&s_can) == 0) return false;
    FDCAN_TxHeaderTypeDef h = {};
    h.Identifier = f.id & 0x7FF;
    h.IdType = FDCAN_STANDARD_ID;
    h.TxFrameType = FDCAN_DATA_FRAME;
    h.DataLength = f.len > 8 ? 8 : f.len;  // FDCAN_DLC_BYTES_n == n in this HAL
    h.ErrorStateIndicator = FDCAN_ESI_ACTIVE;
    h.BitRateSwitch = FDCAN_BRS_OFF;
    h.FDFormat = FDCAN_CLASSIC_CAN;
    h.TxEventFifoControl = FDCAN_NO_TX_EVENTS;
    h.MessageMarker = 0;
    return HAL_FDCAN_AddMessageToTxFifoQ(&s_can, &h, const_cast<uint8_t*>(f.data)) == HAL_OK;
}

bool Bus::receive(mcan::Frame& f) {
    if (s_rxTail == s_rxHead) return false;
    f = s_rx[s_rxTail];
    s_rxTail = (uint8_t)((s_rxTail + 1) & (RX_RING - 1));
    return true;
}

node::BusStats Bus::stats() {
    node::BusStats s;
    FDCAN_ErrorCountersTypeDef e;
    if (HAL_FDCAN_GetErrorCounters(&s_can, &e) == HAL_OK) {
        s.tec = (uint8_t)e.TxErrorCnt;
        s.rec = (uint8_t)e.RxErrorCnt;
    }
    s.errorPassive = (FDCAN1->PSR & FDCAN_PSR_EP) != 0;
    s.busOffSeen = s_busOffSeen;
    s.rxOverflow = s_rxOverflow;
    return s;
}

// Bus-off puts the controller in INIT. Leave INIT after a pause; the
// controller then waits for 129 x 11 recessive bits before it rejoins.
void Bus::poll() {
    if ((FDCAN1->PSR & FDCAN_PSR_BO) && (FDCAN1->CCCR & FDCAN_CCCR_INIT) && millis() - s_busOffAt >= 100) {
        FDCAN1->CCCR &= ~FDCAN_CCCR_INIT;
        s_busOffAt = millis();
    }
}

// ------------------------------------------------------------------ stepper
//
// TIM3 counts at 8 MHz. A step is one or more timer periods; the step pulse
// (PWM mode 2: output high from CCR1 to the end of the period, 2 us) comes at
// the end of the step's last period, and the update interrupt that follows
// counts it. Steps longer than one period (< 122 steps/s) are split into
// periods of at most 65535 ticks; the request is re-read at every period, so
// a new rate takes effect within 8.2 ms even at very low speeds. ARR and
// CCR1 are written without preload right after the update event, when the
// counter is still far below both. stopAt is checked before every step.

static constexpr uint32_t TICK_HZ = 8000000;
static constexpr uint32_t PULSE_TICKS = 16;         // 2 us high
static constexpr uint32_t MIN_STEP_TICKS = 80;      // 100 k steps/s
static constexpr uint32_t MAX_STEP_TICKS = 1u << 26;  // ~8 s per step
static constexpr uint32_t IDLE_TICKS = 8000;        // poll for requests every 1 ms

static volatile int32_t s_reqTicks = 0;  // signed: direction; 0 = stop
static volatile int32_t s_pos = 0;
static volatile bool s_stopOn = false;
static volatile int32_t s_stopAt = 0;
static int32_t s_dir = 0;
static bool s_inStep = false, s_pulsing = false;
static uint32_t s_elapsed = 0;

static inline void stepIdle() {
    TIM3->ARR = IDLE_TICKS - 1;
    TIM3->CCR1 = 0xFFFF;
    s_pulsing = false;
    s_inStep = false;
}

extern "C" void TIM3_TIM4_IRQHandler(void) {
    if (!(TIM3->SR & TIM_SR_UIF)) return;
    TIM3->SR = ~TIM_SR_UIF;
    const uint32_t last = TIM3->ARR + 1;
    if (s_pulsing) {
        s_pos += s_dir;
        s_inStep = false;
        s_pulsing = false;
    } else if (s_inStep) {
        s_elapsed += last;
    }
    const int32_t r = s_reqTicks;
    const int32_t d = r > 0 ? 1 : (r < 0 ? -1 : 0);
    if (s_inStep && d != s_dir) s_inStep = false;  // reversal or stop: drop the partial step
    if (d == 0 || (s_stopOn && s_pos == s_stopAt)) {
        stepIdle();
        return;
    }
    if (!s_inStep) {
        s_inStep = true;
        s_elapsed = 0;
        s_dir = d;
        if (d > 0) GPIOA->BSRR = GPIO_PIN_7;
        else GPIOA->BRR = GPIO_PIN_7;
    }
    const uint32_t t = (uint32_t)(r < 0 ? -r : r);
    uint32_t rem = t > s_elapsed ? t - s_elapsed : 0;
    if (rem < MIN_STEP_TICKS) rem = MIN_STEP_TICKS;
    if (rem <= 65536) {
        TIM3->ARR = rem - 1;
        TIM3->CCR1 = rem - PULSE_TICKS;
        s_pulsing = true;
    } else {
        const uint32_t sub = rem > 2u * 65535u ? 65535u : rem / 2;
        TIM3->ARR = sub - 1;
        TIM3->CCR1 = 0xFFFF;  // > ARR: no pulse in this period
    }
}

void Stepper::begin() {
    __HAL_RCC_TIM3_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    GPIO_InitTypeDef g = {};
    g.Pin = GPIO_PIN_6;
    g.Mode = GPIO_MODE_AF_PP;
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_HIGH;
    g.Alternate = GPIO_AF1_TIM3;
    HAL_GPIO_Init(GPIOA, &g);

    TIM3->CR1 = 0;
    TIM3->PSC = SystemCoreClock / TICK_HZ - 1;
    TIM3->ARR = IDLE_TICKS - 1;
    TIM3->CCR1 = 0xFFFF;
    TIM3->CCMR1 = TIM_CCMR1_OC1M_0 | TIM_CCMR1_OC1M_1 | TIM_CCMR1_OC1M_2;  // PWM mode 2, no preload
    TIM3->CCER = TIM_CCER_CC1E;
    TIM3->EGR = TIM_EGR_UG;  // load PSC
    TIM3->SR = 0;
    TIM3->DIER = TIM_DIER_UIE;
    HAL_NVIC_SetPriority(TIM3_TIM4_IRQn, 0, 0);
    HAL_NVIC_EnableIRQ(TIM3_TIM4_IRQn);
    TIM3->CR1 = TIM_CR1_CEN;
}

void Stepper::setRate(float r) {
    int32_t t = 0;
    float a = r < 0 ? -r : r;
    if (a > 0) {
        float ticks = (float)TICK_HZ / a;
        uint32_t u = ticks >= (float)MAX_STEP_TICKS ? MAX_STEP_TICKS : (uint32_t)(ticks + 0.5f);
        if (u < MIN_STEP_TICKS) u = MIN_STEP_TICKS;
        t = r < 0 ? -(int32_t)u : (int32_t)u;
    }
    s_reqTicks = t;
}

void Stepper::setStopAt(bool enabled, int32_t p) {
    __disable_irq();
    s_stopAt = p;
    s_stopOn = enabled;
    __enable_irq();
}

int32_t Stepper::position() { return s_pos; }

void Stepper::setPosition(int32_t p) {
    __disable_irq();
    s_pos = p;
    __enable_irq();
}

void Stepper::enableCoils(bool on) { digitalWrite(pins::EN_N, on ? LOW : HIGH); }

// ------------------------------------------------------------------ TMC UART

void TmcUart::begin() {
    __HAL_RCC_USART2_CLK_ENABLE();
    __HAL_RCC_GPIOA_CLK_ENABLE();
    GPIO_InitTypeDef g = {};
    g.Pin = GPIO_PIN_2;
    g.Mode = GPIO_MODE_AF_OD;  // released when idle; 10 k pull-up on the board
    g.Pull = GPIO_NOPULL;
    g.Speed = GPIO_SPEED_FREQ_HIGH;
    g.Alternate = GPIO_AF1_USART2;
    HAL_GPIO_Init(GPIOA, &g);
    USART2->CR1 = 0;
    USART2->BRR = (SystemCoreClock + 115200 / 2) / 115200;
    USART2->CR2 = 0;
    USART2->CR3 = USART_CR3_HDSEL;
#ifdef USART_CR1_FIFOEN
    USART2->CR1 = USART_CR1_FIFOEN;
#endif
    USART2->CR1 |= USART_CR1_TE | USART_CR1_RE | USART_CR1_UE;
}

bool TmcUart::rxByte(uint8_t& b) {
    uint32_t isr = USART2->ISR;
    if (isr & (USART_ISR_ORE | USART_ISR_FE | USART_ISR_NE))
        USART2->ICR = USART_ICR_ORECF | USART_ICR_FECF | USART_ICR_NECF;
    if (!(isr & USART_ISR_RXNE_RXFNE)) return false;
    b = (uint8_t)USART2->RDR;
    return true;
}

// Bytes received while sending (the echo) go to a small buffer so the
// receiver never overruns.
void TmcUart::write(const uint8_t* d, size_t len) {
    for (size_t i = 0; i < len; i++) {
        while (!(USART2->ISR & USART_ISR_TXE_TXFNF)) {}
        USART2->TDR = d[i];
        uint8_t b;
        while (rxByte(b))
            if (count_ < sizeof(buf_)) buf_[(head_ + count_++) % sizeof(buf_)] = b;
    }
    uint32_t t0 = micros();
    while (!(USART2->ISR & USART_ISR_TC) && micros() - t0 < 2000) {}
    uint8_t b;
    while (rxByte(b))
        if (count_ < sizeof(buf_)) buf_[(head_ + count_++) % sizeof(buf_)] = b;
}

size_t TmcUart::read(uint8_t* d, size_t len, uint32_t timeoutMs) {
    size_t n = 0;
    while (n < len) {
        if (count_) {
            d[n++] = buf_[head_];
            head_ = (uint8_t)((head_ + 1) % sizeof(buf_));
            count_--;
            continue;
        }
        uint32_t t0 = millis();
        uint8_t b;
        bool got = false;
        while (!(got = rxByte(b)) && millis() - t0 <= timeoutMs) {}
        if (!got) break;
        d[n++] = b;
    }
    return n;
}

void TmcUart::discardInput() {
    head_ = count_ = 0;
    uint8_t b;
    while (rxByte(b)) {}
}

// ------------------------------------------------------------------ AS5600

static constexpr uint8_t AS5600_ADDR = 0x36;
static constexpr uint8_t AS5600_STATUS = 0x0B, AS5600_RAW_ANGLE = 0x0C, AS5600_AGC = 0x1A;

bool Encoder::begin() {
    Wire.setSCL(pins::I2C_SCL);
    Wire.setSDA(pins::I2C_SDA);
    Wire.begin();
    Wire.setClock(1000000);
    // Fast-mode Plus drive on PB6/PB7.
    __HAL_RCC_SYSCFG_CLK_ENABLE();
    SYSCFG->CFGR1 |= SYSCFG_CFGR1_I2C_PB6_FMP | SYSCFG_CFGR1_I2C_PB7_FMP;
    uint8_t s;
    return readRegs(AS5600_STATUS, &s, 1);
}

bool Encoder::readRegs(uint8_t reg, uint8_t* d, uint8_t n) {
    Wire.beginTransmission(AS5600_ADDR);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom(AS5600_ADDR, n) != n) return false;
    for (uint8_t i = 0; i < n; i++) d[i] = (uint8_t)Wire.read();
    return true;
}

bool Encoder::readRawAngle(uint16_t& raw) {
    uint8_t d[2];
    if (!readRegs(AS5600_RAW_ANGLE, d, 2)) return false;
    raw = (uint16_t)(((d[0] & 0x0F) << 8) | d[1]);
    return true;
}

bool Encoder::readDiag(node::EncoderDiag& diag) {
    uint8_t s, m[3];
    if (!readRegs(AS5600_STATUS, &s, 1)) return false;
    if (!readRegs(AS5600_AGC, m, 3)) return false;  // AGC, MAGNITUDE hi, lo
    diag.status = s;
    diag.agc = m[0];
    diag.magnitude = (uint16_t)(((m[1] & 0x0F) << 8) | m[2]);
    return true;
}

// ------------------------------------------------------------------ flash

bool Flash::erase(uint32_t page) {
    if (page >= PAGES) return false;
    FLASH_EraseInitTypeDef e = {};
    e.TypeErase = FLASH_TYPEERASE_PAGES;
#ifdef FLASH_BANK_1
    e.Banks = FLASH_BANK_1;
#endif
    e.Page = FIRST_PAGE + page;
    e.NbPages = 1;
    uint32_t bad = 0;
    HAL_FLASH_Unlock();
    bool ok = HAL_FLASHEx_Erase(&e, &bad) == HAL_OK;
    HAL_FLASH_Lock();
    return ok;
}

bool Flash::program(uint32_t page, uint32_t off, const uint8_t* d, uint32_t len) {
    if (page >= PAGES || off % 8 || len % 8 || off + len > PAGE) return false;
    const uint32_t addr = BASE + page * PAGE + off;
    for (uint32_t i = 0; i < len; i++)
        if (((const volatile uint8_t*)addr)[i] != 0xFF) return false;  // double words program only once
    bool ok = true;
    HAL_FLASH_Unlock();
    for (uint32_t i = 0; ok && i < len; i += 8) {
        uint64_t v;
        memcpy(&v, d + i, 8);
        ok = HAL_FLASH_Program(FLASH_TYPEPROGRAM_DOUBLEWORD, addr + i, v) == HAL_OK;
    }
    HAL_FLASH_Lock();
    return ok;
}

void Flash::read(uint32_t page, uint32_t off, uint8_t* d, uint32_t len) {
    memcpy(d, (const void*)(BASE + page * PAGE + off), len);
}

}  // namespace stm32
