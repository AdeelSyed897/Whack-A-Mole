/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */

#include <stdio.h>
#include <string.h>

#include "Adafruit_ST7735_Macros.h"
#include "Adafruit_TFTShield18_Macros.h"
#include "dwt_module.h"
#include "Adafruit_TFTShield18_API.h"
#include "Adafruit_ST7735_API.h"
#include "stm32h5xx_hal.h"

#include "buzzer.h"
#include "stm32h5xx_hal_tim.h"

/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */
  typedef struct {
      GPIO_TypeDef *port;
      uint16_t pin;
      uint16_t color;
      Note note;
  } BoardSquare;

  typedef struct {
      int square;
      int rows;
      uint32_t spawnedAt;
      uint32_t visibleMs;
      bool golden;
  } Mole;

  typedef enum {
      WELCOME,
      COUNTDOWN,
      PLAYING,
      PAUSED,
      WIN,
      LOSE
  } GameState;

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
#define BOARD_COLUMNS 3
#define BOARD_SIZE 6
#define SQUARE_SIZE 44
#define SQUARE_SPACING 52
#define MOLE_WIDTH 24
#define MOLE_HEIGHT 20
#define DIFFICULTY_SAMPLE_MS 50U
#define POT_ADC_COUNTS 4096U
#define POT_ADC_TIMEOUT_MS 2U
#define MOLE_STEP_MS 8U
#define MOLE_TRAVEL_MS (MOLE_HEIGHT * MOLE_STEP_MS)
#define MOLE_GAP_MS 300U
#define GOLDEN_SPAWN_ODDS 5U
#define GOLDEN_POINTS 3
#define BUTTON_DEBOUNCE_MS 25U
#define FEEDBACK_BEEP_MS 100U
#define ROUND_TUNE_LENGTH 3
#define STARTING_LIVES 3
#define WIN_SCORE 5

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/

COM_InitTypeDef BspCOMInit;

I2C_HandleTypeDef hi2c1;
DMA_HandleTypeDef handle_GPDMA1_Channel6;
DMA_HandleTypeDef handle_GPDMA1_Channel5;

RNG_HandleTypeDef hrng;

SPI_HandleTypeDef hspi2;
DMA_HandleTypeDef handle_GPDMA1_Channel7;

TIM_HandleTypeDef htim1;

/* USER CODE BEGIN PV */

/* Top row: buttons 6, 5, 4. Bottom row: buttons 3, 2, 1. */
static const BoardSquare board[BOARD_SIZE] = {
  {GPIOB, GPIO_PIN_5,  ST7735_WHITE,  NOTE_A},
  {GPIOC, GPIO_PIN_10, ST7735_WHITE,  NOTE_G},
  {GPIOC, GPIO_PIN_11, ST7735_YELLOW, NOTE_F},
  {GPIOB, GPIO_PIN_8,  ST7735_BLUE,   NOTE_E},
  {GPIOC, GPIO_PIN_12, ST7735_GREEN,  NOTE_D},
  {GPIOB, GPIO_PIN_13, ST7735_RED,    NOTE_C}
};

static const Note winTune[ROUND_TUNE_LENGTH] = {NOTE_C, NOTE_E, NOTE_G};
static const Note loseTune[ROUND_TUNE_LENGTH] = {NOTE_G, NOTE_D, NOTE_A};

static const struct {
    const char *label;
    uint32_t moleVisibleMs;
} difficulties[] = {
    {"Easy", 2500U},
    {"Medium", 2000U},
    {"Hard", 1000U}
};

GameState gameState = WELCOME;
uint32_t lastButtonState = TFTSHIELD_BUTTON_ALL;

Buzzer buzzer1 = {
  &htim1,
  TIM_CHANNEL_1,
  false
};

/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MPU_Config(void);
static void MX_GPIO_Init(void);
static void MX_GPDMA1_Init(void);
static void MX_I2C1_Init(void);
static void MX_ICACHE_Init(void);
static void MX_SPI2_Init(void);
static void MX_RNG_Init(void);
static void MX_TIM1_Init(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */
static void showHighScore(int highScore, int16_t y) {
    char label[24];
    snprintf(label, sizeof(label), "High score: %d", highScore);
    Display_setTextSize(1, 1);
    Display_setTextColor(ST7735_WHITE);
    Display_setCursor((Display_width() - 6 * (int16_t)strlen(label)) / 2, y);
    Display_print(label);
}

static void initDifficultyAdc(void) {
    GPIO_InitTypeDef potPin = {0};
    potPin.Pin = GPIO_PIN_0;
    potPin.Mode = GPIO_MODE_ANALOG;
    potPin.Pull = GPIO_NOPULL;
    HAL_GPIO_Init(GPIOA, &potPin);

    RCC->AHB2ENR |= RCC_AHB2ENR_ADCEN;
    (void)RCC->AHB2ENR;
    MODIFY_REG(ADC12_COMMON->CCR, ADC_CCR_CKMODE | ADC_CCR_PRESC, ADC_CCR_CKMODE);
    MODIFY_REG(ADC1->CR, ADC_CR_DEEPPWD | ADC_CR_ADCALDIF, ADC_CR_ADVREGEN);
    HAL_Delay(1);  // Let the ADC voltage regulator stabilize.

    ADC1->CFGR = 0;  // 12-bit, right-aligned, one conversion per software trigger.
    ADC1->SQR1 = 0;  // One regular conversion, with channel 0 at rank 1.
    ADC1->OR |= ADC_OR_OP0;  // Connect the PA0 analog input to channel 0.
    ADC1->DIFSEL &= ~ADC_DIFSEL_DIFSEL_0;
    MODIFY_REG(ADC1->SMPR1, ADC_SMPR1_SMP0, ADC_SMPR1_SMP0);  // 640.5 ADC cycles.

    ADC1->CR |= ADC_CR_ADCAL;
    uint32_t started = HAL_GetTick();
    while (ADC1->CR & ADC_CR_ADCAL) {
        if (HAL_GetTick() - started >= POT_ADC_TIMEOUT_MS) {
            return;
        }
    }
    HAL_Delay(1);  // Leave at least four ADC clocks between calibration and enable.
    ADC1->ISR = ADC_ISR_ADRDY;
    ADC1->CR |= ADC_CR_ADEN;
}

static int readPotentiometer(void) {
    if (!(ADC1->ISR & ADC_ISR_ADRDY)) {
        return -1;
    }
    if (!(ADC1->ISR & ADC_ISR_EOC) && !(ADC1->CR & ADC_CR_ADSTART)) {
        ADC1->ISR = ADC_ISR_EOS | ADC_ISR_OVR;
        ADC1->CR |= ADC_CR_ADSTART;
    }
    uint32_t started = HAL_GetTick();
    while (!(ADC1->ISR & ADC_ISR_EOC)) {
        if (HAL_GetTick() - started >= POT_ADC_TIMEOUT_MS) {
            return -1;
        }
    }

    return (int)(ADC1->DR & ADC_DR_RDATA);
}

static unsigned int difficultyForReading(int reading, unsigned int current) {
    if (reading < 0 || (unsigned int)reading >= POT_ADC_COUNTS) {
        return current;
    }
    return (unsigned int)reading * (sizeof(difficulties) / sizeof(difficulties[0])) / POT_ADC_COUNTS;
}

static void showDifficulty(unsigned int difficulty) {
    char label[24];
    snprintf(label, sizeof(label), "Difficulty: %-6s", difficulties[difficulty].label);
    Display_setTextSize(1, 1);
    Display_setTextColorWithBg(ST7735_WHITE, ST7735_BLACK);
    Display_setCursor(26, 81);
    Display_print(label);
}

static void showWelcome(int highScore, unsigned int difficulty) {
    gameState = WELCOME;
    buzzerDisable(&buzzer1);

    Display_fillScreen(ST7735_BLACK);

    Display_setTextSize(2, 2);
    Display_setTextColor(ST7735_WHITE);
    Display_setCursor(8, 25);
    Display_print("Whack A Mole");

    Display_setTextSize(1, 1);
    Display_setCursor(32, 48);
    Display_print("ECE 2049 - Lab 3");
    showHighScore(highScore, 68);
    showDifficulty(difficulty);

    Display_setTextColor(ST7735_YELLOW);
    Display_setCursor(32, 95);
    Display_print("Press A to Start");
}

static void showCountdown(uint32_t seconds) {
    char digit[] = { "0123"[seconds], '\0' };

    Display_setTextSize(3, 3);
    Display_setTextColorWithBg(ST7735_WHITE, ST7735_BLACK);
    Display_setCursor(71, 52);
    Display_print(digit);
}

static void showLives(int lives) {
    char label[] = "Lives: 0";
    label[7] = '0' + lives;
    Display_setTextSize(1, 1);
    Display_setTextColorWithBg(ST7735_WHITE, ST7735_BLACK);
    Display_setCursor(6, 4);
    Display_print(label);
}

static void showScore(int score) {
    char label[16];
    snprintf(label, sizeof(label), "Score: %-2d", score);
    Display_setTextSize(1, 1);
    Display_setTextColorWithBg(ST7735_WHITE, ST7735_BLACK);
    Display_setCursor(100, 4);
    Display_print(label);
}

static void showRoundEnd(GameState result, int highScore) {
    gameState = result;
    Display_fillScreen(ST7735_BLACK);
    Display_setTextSize(2, 2);
    Display_setTextColor(ST7735_WHITE);
    Display_setCursor(result == WIN ? 38 : 26, 45);
    Display_print(result == WIN ? "YOU WIN" : "GAME OVER");
    Display_setTextSize(1, 1);
    Display_setCursor(29, 75);
    Display_print("Press A for menu");
    showHighScore(highScore, 95);
}

static int16_t squareX(int index) {
    return 6 + (index % BOARD_COLUMNS) * SQUARE_SPACING;
}

static int16_t squareY(int index) {
    return 16 + (index / BOARD_COLUMNS) * SQUARE_SPACING;
}

static void drawMole(int index, int visibleRows, bool golden) {
    static uint16_t pixels[MOLE_HEIGHT * MOLE_WIDTH];
    uint16_t body = golden ? Display_color565(255, 174, 0) : Display_color565(135, 83, 48);
    uint16_t nose = golden ? Display_color565(145, 66, 0) : Display_color565(255, 150, 170);
    const struct {
        int x, y, width, height;
        uint16_t color;
    } parts[] = {
        {4, 0, 16, 4, body},
        {0, 4, MOLE_WIDTH, 16, body},
        {6, 7, 2, 3, ST7735_BLACK},
        {16, 7, 2, 3, ST7735_BLACK},
        {10, 11, 4, 3, nose},
        {10, 15, 4, 3, ST7735_WHITE}
    };

    for (int i = 0; i < MOLE_HEIGHT * MOLE_WIDTH; i++) {
        pixels[i] = board[index].color;
    }
    for (unsigned int i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
        int top = parts[i].y + MOLE_HEIGHT - visibleRows;
        for (int y = top; y < top + parts[i].height && y < MOLE_HEIGHT; y++) {
            for (int x = parts[i].x; x < parts[i].x + parts[i].width; x++) {
                pixels[y * MOLE_WIDTH + x] = parts[i].color;
            }
        }
    }
    Display_drawRGBBitmap(squareX(index) + (SQUARE_SIZE - MOLE_WIDTH) / 2,
                          squareY(index) + (SQUARE_SIZE - MOLE_HEIGHT) / 2,
                          pixels, MOLE_WIDTH, MOLE_HEIGHT);
}

static Mole *moleAtSquare(Mole *regular, Mole *golden, int index) {
    if (regular->square == index) {
        return regular;
    }
    if (golden->square == index) {
        return golden;
    }
    return NULL;
}

static void drawSquare(int index, bool selected, const Mole *mole) {
    int16_t x = squareX(index);
    int16_t y = squareY(index);

    Display_fillRect(x, y, SQUARE_SIZE, SQUARE_SIZE, board[index].color);
    if (mole != NULL && mole->rows > 0) {
        drawMole(index, mole->rows, mole->golden);
    }
    if (selected) {
        Display_drawRect(x + 3, y + 3, SQUARE_SIZE - 6, SQUARE_SIZE - 6, ST7735_BLACK);
        Display_drawRect(x + 4, y + 4, SQUARE_SIZE - 8, SQUARE_SIZE - 8, ST7735_WHITE);
    }
}

static void removeMole(Mole *mole) {
    drawMole(mole->square, 0, mole->golden);
    mole->square = -1;
    mole->rows = 0;
}

static bool updateMole(Mole *mole, uint32_t now) {
    if (mole->square < 0) {
        return false;
    }

    uint32_t elapsed = now - mole->spawnedAt;
    if (elapsed >= mole->visibleMs + MOLE_TRAVEL_MS) {
        removeMole(mole);
        return true;
    }

    int nextRows = MOLE_HEIGHT;
    if (elapsed < MOLE_TRAVEL_MS) {
        nextRows = (int)(elapsed / MOLE_STEP_MS);
    }
    else if (elapsed >= mole->visibleMs) {
        nextRows -= (int)((elapsed - mole->visibleMs) / MOLE_STEP_MS);
    }
    if (nextRows != mole->rows) {
        drawMole(mole->square, nextRows, mole->golden);
        mole->rows = nextRows;
    }
    return false;
}

static void spawnMoles(Mole *regular, Mole *golden, uint32_t visibleMs, uint32_t randomNumber) {
    uint32_t now = HAL_GetTick();
    int regularSquare = (int)(randomNumber % BOARD_SIZE);
    *regular = (Mole){.square = regularSquare, .spawnedAt = now, .visibleMs = visibleMs};

    uint32_t bonusRoll = randomNumber / BOARD_SIZE;
    if (bonusRoll % GOLDEN_SPAWN_ODDS == 0U) {
        int goldenSquare = (int)((bonusRoll / GOLDEN_SPAWN_ODDS) % (BOARD_SIZE - 1));
        if (goldenSquare >= regularSquare) {
            goldenSquare++;
        }
        *golden = (Mole){.square = goldenSquare, .spawnedAt = now,
                         .visibleMs = visibleMs * 3U / 4U, .golden = true};
    }
}

static int readSquarePress(uint32_t now) {
    static bool rawPressed[BOARD_SIZE];
    static bool stablePressed[BOARD_SIZE];
    static uint32_t changedAt[BOARD_SIZE];
    int pressedSquare = -1;

    for (int i = 0; i < BOARD_SIZE; i++) {
        bool pressed = HAL_GPIO_ReadPin(board[i].port, board[i].pin) == GPIO_PIN_RESET;
        if (pressed != rawPressed[i]) {
            rawPressed[i] = pressed;
            changedAt[i] = now;
        }
        if (pressed != stablePressed[i] && now - changedAt[i] >= BUTTON_DEBOUNCE_MS) {
            stablePressed[i] = pressed;
            if (pressed) {
                pressedSquare = i;
            }
        }
    }
    return pressedSquare;
}

static int joystickDestination(int selectedSquare, uint32_t newPresses) {
    int column = selectedSquare % BOARD_COLUMNS;

    if ((newPresses & TFTSHIELD_BUTTON_UP) && selectedSquare >= BOARD_COLUMNS) {
        return selectedSquare - BOARD_COLUMNS;
    }
    if ((newPresses & TFTSHIELD_BUTTON_DOWN) && selectedSquare + BOARD_COLUMNS < BOARD_SIZE) {
        return selectedSquare + BOARD_COLUMNS;
    }
    if ((newPresses & TFTSHIELD_BUTTON_LEFT) && column > 0) {
        return selectedSquare - 1;
    }
    if ((newPresses & TFTSHIELD_BUTTON_RIGHT) && column < BOARD_COLUMNS - 1) {
        return selectedSquare + 1;
    }
    return -1;
}

/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* MPU Configuration--------------------------------------------------------*/
  MPU_Config();

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_GPDMA1_Init();
  MX_I2C1_Init();
  MX_ICACHE_Init();
  MX_SPI2_Init();
  MX_RNG_Init();
  MX_TIM1_Init();
  /* USER CODE BEGIN 2 */

  /* USER CODE END 2 */

  /* Initialize leds */
  BSP_LED_Init(LED_GREEN);

  /* Initialize USER push-button, will be used to trigger an interrupt each time it's pressed.*/
  BSP_PB_Init(BUTTON_USER, BUTTON_MODE_EXTI);

  /* Initialize COM1 port (115200, 8 bits (7-bit data + 1 stop bit), no parity */
  BspCOMInit.BaudRate   = 115200;
  BspCOMInit.WordLength = COM_WORDLENGTH_8B;
  BspCOMInit.StopBits   = COM_STOPBITS_1;
  BspCOMInit.Parity     = COM_PARITY_NONE;
  BspCOMInit.HwFlowCtl  = COM_HWCONTROL_NONE;
  if (BSP_COM_Init(COM1, &BspCOMInit) != BSP_ERROR_NONE)
  {
    Error_Handler();
  }

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */

  // Enable the DWT delay timer module
  DWT_Init();
  if(!DWT_CheckInitialized()) printf("DWT failed to initialize!\n\r");

  // Initialize the TFT shield object in code and on chip, with failure handling
  TFTShield18_create(&hi2c1);
  if (!TFTShield18_begin())
  {
    printf("Failed to initialize TFT shield!\n\r");
    return 1;
  } else {
    printf("TFT shield initialized successfully!\n\r");
  }

  // Software reset the entire TFT shield to restore it to a known empty startup state
  TFTShield18_tftReset(true);
  DWT_delayMs(100);

  // Initialize the display object and the display itself to support graphics operations. No error handling is
  // provided since there is no way to read the status from the display. Proper operation of the display and response
  // to graphics commands provide enough confidence that the display is working correctly.
  Display_create(&hspi2, DISP_CS_Pin, DISP_CS_GPIO_Port, DISP_DCX_SEL_Pin, DISP_DCX_SEL_GPIO_Port);
  Display_init(INITR_BLACKTAB);
  DWT_delayMs(100);

  // Set the display to be in landscape mode and clear the screen
  Display_setRotation(1);
  Display_fillScreen(ST77XX_WHITE);

  // Turn on the TFT shield backlight to its maximum value
  TFTShield18_setBacklight(TFTSHIELD_BACKLIGHT_ON);

  /* Place extra user setup code here */
  initDifficultyAdc();
  int highScore = 0;
  unsigned int difficulty = difficultyForReading(readPotentiometer(), 0);
  uint32_t difficultySampledAt = HAL_GetTick();
  uint32_t moleVisibleMs = difficulties[difficulty].moleVisibleMs;
  showWelcome(highScore, difficulty);

  uint32_t countdownStart = 0;
  uint32_t countdownShown = 0;
  uint32_t beepStarted = 0;
  int nextTuneNote = ROUND_TUNE_LENGTH;
  uint32_t spawnGapStarted = 0;
  int selectedSquare = -1;
  Mole regularMole = {.square = -1};
  Mole goldenMole = {.square = -1};
  int lives = STARTING_LIVES;
  int score = 0;

  while (1) {
      uint32_t buttons = TFTShield18_readButtons();
      int pressedSquare = readSquarePress(HAL_GetTick());
      Note feedbackNote = 0;

      uint32_t newPresses = lastButtonState & ~buttons;
      lastButtonState = buttons;

      if (gameState == WELCOME && HAL_GetTick() - difficultySampledAt >= DIFFICULTY_SAMPLE_MS) {
          unsigned int updatedDifficulty = difficultyForReading(readPotentiometer(), difficulty);
          difficultySampledAt = HAL_GetTick();
          if (updatedDifficulty != difficulty) {
              difficulty = updatedDifficulty;
              showDifficulty(difficulty);
          }
      }

      if (newPresses & TFTSHIELD_BUTTON_1) {
          if (gameState == WELCOME) {
              moleVisibleMs = difficulties[difficulty].moleVisibleMs;
              gameState = COUNTDOWN;
              Display_fillScreen(ST7735_BLACK);
              showCountdown(3);
              countdownShown = 3;
              countdownStart = HAL_GetTick();
          }
          else {
              difficulty = difficultyForReading(readPotentiometer(), difficulty);
              difficultySampledAt = HAL_GetTick();
              showWelcome(highScore, difficulty);
          }
      }

      if (gameState == COUNTDOWN) {
          uint32_t elapsedSeconds = (HAL_GetTick() - countdownStart) / 1000U;
          if (elapsedSeconds >= 3U) {
              gameState = PLAYING;
              selectedSquare = 0;
              regularMole.square = -1;
              goldenMole.square = -1;
              lives = STARTING_LIVES;
              score = 0;
              Display_fillScreen(ST7735_BLACK);
              showLives(lives);
              showScore(score);
              for (int i = 0; i < BOARD_SIZE; i++) {
                  drawSquare(i, i == selectedSquare, NULL);
              }
              spawnGapStarted = HAL_GetTick();
          }
          else {
              uint32_t secondsLeft = 3U - elapsedSeconds;
              if (secondsLeft != countdownShown) {
                  showCountdown(secondsLeft);
                  countdownShown = secondsLeft;
              }
          }
      }

      if (buzzer1.currBuzzerState && HAL_GetTick() - beepStarted >= FEEDBACK_BEEP_MS) {
          buzzerDisable(&buzzer1);
      }

      if (gameState == PLAYING && pressedSquare < 0) {
          pressedSquare = joystickDestination(selectedSquare, newPresses);
      }

      if (gameState == PLAYING && pressedSquare >= 0) {
          if (pressedSquare != selectedSquare) {
              drawSquare(selectedSquare, false, moleAtSquare(&regularMole, &goldenMole, selectedSquare));
              selectedSquare = pressedSquare;
              drawSquare(selectedSquare, true, moleAtSquare(&regularMole, &goldenMole, selectedSquare));
          }

          feedbackNote = board[pressedSquare].note;
      }

      if (gameState == PLAYING) {
          int previousLives = lives;
          uint32_t now = HAL_GetTick();
          bool hadMoles = regularMole.square >= 0 || goldenMole.square >= 0;
          bool swing = (newPresses & TFTSHIELD_BUTTON_2) != 0;
          Mole *target = moleAtSquare(&regularMole, &goldenMole, selectedSquare);
          bool hit = swing && target != NULL && target->rows > 0 && now - target->spawnedAt < target->visibleMs;
          if (swing) {
              feedbackNote = hit ? NOTE_G_SHARP : NOTE_B_FLAT;
              if (!hit) {
                  lives--;
              }
          }

          if (hit) {
              score += target->golden ? GOLDEN_POINTS : 1;
              if (score > highScore) {
                  highScore = score;
              }
              removeMole(target);
          }
          if (updateMole(&regularMole, now) && lives > 0) {
              lives--;
          }
          if (updateMole(&goldenMole, now) && lives > 0) {
              lives--;
          }

          if (regularMole.square < 0 && goldenMole.square < 0) {
              if (hadMoles) {
                  spawnGapStarted = HAL_GetTick();
              }
              else if (now - spawnGapStarted >= MOLE_GAP_MS && lives > 0) {
                  uint32_t randomNumber;
                  if (HAL_RNG_GenerateRandomNumber(&hrng, &randomNumber) == HAL_OK) {
                      spawnMoles(&regularMole, &goldenMole, moleVisibleMs, randomNumber);
                  }
                  spawnGapStarted = HAL_GetTick();
              }
          }

          if (score >= WIN_SCORE || lives == 0) {
              showRoundEnd(score >= WIN_SCORE ? WIN : LOSE, highScore);
              nextTuneNote = 0;
          }
          else {
              if (hit) {
                  showScore(score);
              }
              if (lives != previousLives) {
                  showLives(lives);
              }
          }
      }

      if ((gameState == WIN || gameState == LOSE) && nextTuneNote < ROUND_TUNE_LENGTH &&
          (nextTuneNote == 0 || !buzzer1.currBuzzerState)) {
          const Note *tune = gameState == WIN ? winTune : loseTune;
          feedbackNote = tune[nextTuneNote++];
      }

      if (feedbackNote != 0) {
          buzzerSetNote(&buzzer1, feedbackNote, 1);
          if (!buzzer1.currBuzzerState) {
              buzzerEnable(&buzzer1);
          }
          beepStarted = HAL_GetTick();
      }

    /* USER CODE END WHILE */

    /* USER CODE BEGIN 3 */
  }
/* USER CODE END 3 */
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure the main internal regulator output voltage
  */
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE3);

  while(!__HAL_PWR_GET_FLAG(PWR_FLAG_VOSRDY)) {}

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI48|RCC_OSCILLATORTYPE_HSI
                              |RCC_OSCILLATORTYPE_CSI;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.HSIDiv = RCC_HSI_DIV2;
  RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
  RCC_OscInitStruct.HSI48State = RCC_HSI48_ON;
  RCC_OscInitStruct.CSIState = RCC_CSI_ON;
  RCC_OscInitStruct.CSICalibrationValue = RCC_CSICALIBRATION_DEFAULT;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_ON;
  RCC_OscInitStruct.PLL.PLLSource = RCC_PLL1_SOURCE_CSI;
  RCC_OscInitStruct.PLL.PLLM = 1;
  RCC_OscInitStruct.PLL.PLLN = 45;
  RCC_OscInitStruct.PLL.PLLP = 2;
  RCC_OscInitStruct.PLL.PLLQ = 6;
  RCC_OscInitStruct.PLL.PLLR = 2;
  RCC_OscInitStruct.PLL.PLLRGE = RCC_PLL1_VCIRANGE_2;
  RCC_OscInitStruct.PLL.PLLVCOSEL = RCC_PLL1_VCORANGE_WIDE;
  RCC_OscInitStruct.PLL.PLLFRACN = 0;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2
                              |RCC_CLOCKTYPE_PCLK3;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_HSI;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;
  RCC_ClkInitStruct.APB3CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_1) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure the programming delay
  */
  __HAL_FLASH_SET_PROGRAM_DELAY(FLASH_PROGRAMMING_DELAY_0);
}

/**
  * @brief GPDMA1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPDMA1_Init(void)
{

  /* USER CODE BEGIN GPDMA1_Init 0 */

  /* USER CODE END GPDMA1_Init 0 */

  /* Peripheral clock enable */
  __HAL_RCC_GPDMA1_CLK_ENABLE();

  /* GPDMA1 interrupt Init */
    HAL_NVIC_SetPriority(GPDMA1_Channel5_IRQn, 0, 0);
    HAL_NVIC_EnableIRQ(GPDMA1_Channel5_IRQn);
    HAL_NVIC_SetPriority(GPDMA1_Channel6_IRQn, 0, 0);
    HAL_NVIC_EnableIRQ(GPDMA1_Channel6_IRQn);
    HAL_NVIC_SetPriority(GPDMA1_Channel7_IRQn, 0, 0);
    HAL_NVIC_EnableIRQ(GPDMA1_Channel7_IRQn);

  /* USER CODE BEGIN GPDMA1_Init 1 */

  /* USER CODE END GPDMA1_Init 1 */
  /* USER CODE BEGIN GPDMA1_Init 2 */

  /* USER CODE END GPDMA1_Init 2 */

}

/**
  * @brief I2C1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_I2C1_Init(void)
{

  /* USER CODE BEGIN I2C1_Init 0 */

  /* USER CODE END I2C1_Init 0 */

  /* USER CODE BEGIN I2C1_Init 1 */

  /* USER CODE END I2C1_Init 1 */
  hi2c1.Instance = I2C1;
  hi2c1.Init.Timing = 0x00707CBB;
  hi2c1.Init.OwnAddress1 = 0;
  hi2c1.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
  hi2c1.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
  hi2c1.Init.OwnAddress2 = 0;
  hi2c1.Init.OwnAddress2Masks = I2C_OA2_NOMASK;
  hi2c1.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
  hi2c1.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
  if (HAL_I2C_Init(&hi2c1) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure Analogue filter
  */
  if (HAL_I2CEx_ConfigAnalogFilter(&hi2c1, I2C_ANALOGFILTER_ENABLE) != HAL_OK)
  {
    Error_Handler();
  }

  /** Configure Digital filter
  */
  if (HAL_I2CEx_ConfigDigitalFilter(&hi2c1, 0) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN I2C1_Init 2 */

  /* USER CODE END I2C1_Init 2 */

}

/**
  * @brief ICACHE Initialization Function
  * @param None
  * @retval None
  */
static void MX_ICACHE_Init(void)
{

  /* USER CODE BEGIN ICACHE_Init 0 */

  /* USER CODE END ICACHE_Init 0 */

  /* USER CODE BEGIN ICACHE_Init 1 */

  /* USER CODE END ICACHE_Init 1 */

  /** Enable instruction cache (default 2-ways set associative cache)
  */
  if (HAL_ICACHE_Enable() != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN ICACHE_Init 2 */

  /* USER CODE END ICACHE_Init 2 */

}

/**
  * @brief RNG Initialization Function
  * @param None
  * @retval None
  */
static void MX_RNG_Init(void)
{

  /* USER CODE BEGIN RNG_Init 0 */

  /* USER CODE END RNG_Init 0 */

  /* USER CODE BEGIN RNG_Init 1 */

  /* USER CODE END RNG_Init 1 */
  hrng.Instance = RNG;
  hrng.Init.ClockErrorDetection = RNG_CED_ENABLE;
  if (HAL_RNG_Init(&hrng) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN RNG_Init 2 */

  /* USER CODE END RNG_Init 2 */

}

/**
  * @brief SPI2 Initialization Function
  * @param None
  * @retval None
  */
static void MX_SPI2_Init(void)
{

  /* USER CODE BEGIN SPI2_Init 0 */

  /* USER CODE END SPI2_Init 0 */

  /* USER CODE BEGIN SPI2_Init 1 */

  /* USER CODE END SPI2_Init 1 */
  /* SPI2 parameter configuration*/
  hspi2.Instance = SPI2;
  hspi2.Init.Mode = SPI_MODE_MASTER;
  hspi2.Init.Direction = SPI_DIRECTION_1LINE;
  hspi2.Init.DataSize = SPI_DATASIZE_8BIT;
  hspi2.Init.CLKPolarity = SPI_POLARITY_LOW;
  hspi2.Init.CLKPhase = SPI_PHASE_1EDGE;
  hspi2.Init.NSS = SPI_NSS_SOFT;
  hspi2.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_2;
  hspi2.Init.FirstBit = SPI_FIRSTBIT_MSB;
  hspi2.Init.TIMode = SPI_TIMODE_DISABLE;
  hspi2.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
  hspi2.Init.CRCPolynomial = 0x7;
  hspi2.Init.NSSPMode = SPI_NSS_PULSE_ENABLE;
  hspi2.Init.NSSPolarity = SPI_NSS_POLARITY_LOW;
  hspi2.Init.FifoThreshold = SPI_FIFO_THRESHOLD_01DATA;
  hspi2.Init.MasterSSIdleness = SPI_MASTER_SS_IDLENESS_00CYCLE;
  hspi2.Init.MasterInterDataIdleness = SPI_MASTER_INTERDATA_IDLENESS_00CYCLE;
  hspi2.Init.MasterReceiverAutoSusp = SPI_MASTER_RX_AUTOSUSP_DISABLE;
  hspi2.Init.MasterKeepIOState = SPI_MASTER_KEEP_IO_STATE_DISABLE;
  hspi2.Init.IOSwap = SPI_IO_SWAP_DISABLE;
  hspi2.Init.ReadyMasterManagement = SPI_RDY_MASTER_MANAGEMENT_INTERNALLY;
  hspi2.Init.ReadyPolarity = SPI_RDY_POLARITY_HIGH;
  if (HAL_SPI_Init(&hspi2) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN SPI2_Init 2 */

  /* USER CODE END SPI2_Init 2 */

}

/**
  * @brief TIM1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_TIM1_Init(void)
{

  /* USER CODE BEGIN TIM1_Init 0 */

  /* USER CODE END TIM1_Init 0 */

  TIM_MasterConfigTypeDef sMasterConfig = {0};
  TIM_OC_InitTypeDef sConfigOC = {0};
  TIM_BreakDeadTimeConfigTypeDef sBreakDeadTimeConfig = {0};

  /* USER CODE BEGIN TIM1_Init 1 */

  /* USER CODE END TIM1_Init 1 */
  htim1.Instance = TIM1;
  htim1.Init.Prescaler = 0;
  htim1.Init.CounterMode = TIM_COUNTERMODE_UP;
  htim1.Init.Period = 1400;
  htim1.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim1.Init.RepetitionCounter = 0;
  htim1.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_DISABLE;
  if (HAL_TIM_PWM_Init(&htim1) != HAL_OK)
  {
    Error_Handler();
  }
  sMasterConfig.MasterOutputTrigger = TIM_TRGO_RESET;
  sMasterConfig.MasterOutputTrigger2 = TIM_TRGO2_RESET;
  sMasterConfig.MasterSlaveMode = TIM_MASTERSLAVEMODE_DISABLE;
  if (HAL_TIMEx_MasterConfigSynchronization(&htim1, &sMasterConfig) != HAL_OK)
  {
    Error_Handler();
  }
  sConfigOC.OCMode = TIM_OCMODE_PWM1;
  sConfigOC.Pulse = 600;
  sConfigOC.OCPolarity = TIM_OCPOLARITY_HIGH;
  sConfigOC.OCNPolarity = TIM_OCNPOLARITY_HIGH;
  sConfigOC.OCFastMode = TIM_OCFAST_DISABLE;
  sConfigOC.OCIdleState = TIM_OCIDLESTATE_RESET;
  sConfigOC.OCNIdleState = TIM_OCNIDLESTATE_RESET;
  if (HAL_TIM_PWM_ConfigChannel(&htim1, &sConfigOC, TIM_CHANNEL_1) != HAL_OK)
  {
    Error_Handler();
  }
  sBreakDeadTimeConfig.OffStateRunMode = TIM_OSSR_DISABLE;
  sBreakDeadTimeConfig.OffStateIDLEMode = TIM_OSSI_DISABLE;
  sBreakDeadTimeConfig.LockLevel = TIM_LOCKLEVEL_OFF;
  sBreakDeadTimeConfig.DeadTime = 0;
  sBreakDeadTimeConfig.BreakState = TIM_BREAK_DISABLE;
  sBreakDeadTimeConfig.BreakPolarity = TIM_BREAKPOLARITY_HIGH;
  sBreakDeadTimeConfig.BreakFilter = 0;
  sBreakDeadTimeConfig.BreakAFMode = TIM_BREAK_AFMODE_INPUT;
  sBreakDeadTimeConfig.Break2State = TIM_BREAK2_DISABLE;
  sBreakDeadTimeConfig.Break2Polarity = TIM_BREAK2POLARITY_HIGH;
  sBreakDeadTimeConfig.Break2Filter = 0;
  sBreakDeadTimeConfig.Break2AFMode = TIM_BREAK_AFMODE_INPUT;
  sBreakDeadTimeConfig.AutomaticOutput = TIM_AUTOMATICOUTPUT_DISABLE;
  if (HAL_TIMEx_ConfigBreakDeadTime(&htim1, &sBreakDeadTimeConfig) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN TIM1_Init 2 */

  /* USER CODE END TIM1_Init 2 */
  HAL_TIM_MspPostInit(&htim1);

}

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  /* USER CODE BEGIN MX_GPIO_Init_1 */

  /* USER CODE END MX_GPIO_Init_1 */

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOC_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();
  __HAL_RCC_GPIOA_CLK_ENABLE();

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(DISP_DCX_SEL_GPIO_Port, DISP_DCX_SEL_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(DISP_CS_GPIO_Port, DISP_CS_Pin, GPIO_PIN_SET);

  /*Configure GPIO pin : DISP_DCX_SEL_Pin */
  GPIO_InitStruct.Pin = DISP_DCX_SEL_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  HAL_GPIO_Init(DISP_DCX_SEL_GPIO_Port, &GPIO_InitStruct);

  /*Configure GPIO pin : DISP_CS_Pin */
  GPIO_InitStruct.Pin = DISP_CS_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_PULLUP;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
  HAL_GPIO_Init(DISP_CS_GPIO_Port, &GPIO_InitStruct);

  /* USER CODE BEGIN MX_GPIO_Init_2 */
  GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
  GPIO_InitStruct.Pull = GPIO_PULLUP;
  GPIO_InitStruct.Pin = GPIO_PIN_5 | GPIO_PIN_8 | GPIO_PIN_13;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);
  GPIO_InitStruct.Pin = GPIO_PIN_10 | GPIO_PIN_11 | GPIO_PIN_12;
  HAL_GPIO_Init(GPIOC, &GPIO_InitStruct);

  /* USER CODE END MX_GPIO_Init_2 */
}

/* USER CODE BEGIN 4 */

/* USER CODE END 4 */

 /* MPU Configuration */

void MPU_Config(void)
{
  MPU_Region_InitTypeDef MPU_InitStruct = {0};
  MPU_Attributes_InitTypeDef MPU_AttributesInit = {0};

  /* Disables the MPU */
  HAL_MPU_Disable();

  /** Initializes and configures the Region 0 and the memory to be protected
  */
  MPU_InitStruct.Enable = MPU_REGION_ENABLE;
  MPU_InitStruct.Number = MPU_REGION_NUMBER0;
  MPU_InitStruct.BaseAddress = 0x08FFF000;
  MPU_InitStruct.LimitAddress = 0x08FFFFFF;
  MPU_InitStruct.AttributesIndex = MPU_ATTRIBUTES_NUMBER0;
  MPU_InitStruct.AccessPermission = MPU_REGION_ALL_RO;
  MPU_InitStruct.DisableExec = MPU_INSTRUCTION_ACCESS_DISABLE;
  MPU_InitStruct.IsShareable = MPU_ACCESS_NOT_SHAREABLE;

  HAL_MPU_ConfigRegion(&MPU_InitStruct);

  /** Initializes and configures the Attribute 0 and the memory to be protected
  */
  MPU_AttributesInit.Number = MPU_ATTRIBUTES_NUMBER0;
  MPU_AttributesInit.Attributes = INNER_OUTER(MPU_NOT_CACHEABLE);

  HAL_MPU_ConfigMemoryAttributes(&MPU_AttributesInit);
  /* Enables the MPU */
  HAL_MPU_Enable(MPU_PRIVILEGED_DEFAULT);

}

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add his own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
