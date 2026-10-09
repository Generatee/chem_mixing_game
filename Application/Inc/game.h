#ifndef GAME_H
#define GAME_H

#include <stdbool.h>
#include <stdint.h>

#define GAME_BAR_WIDTH 60U
#define GAME_MAX_STEPS 6U
#define GAME_SKILL_START_DELAY_MS 700U
#define GAME_POUR_LIMIT_MS 10000U
#define GAME_STIR_MIN_CHECKS 3U
#define GAME_STIR_GOAL_MS 30000U
#define GAME_STIR_LIMIT_MS 60000U
#define GAME_HEAT_GOAL_MS 15000U
#define GAME_HEAT_LIMIT_MS 45000U
#define GAME_HEAT_PROGRESS_RATE 2U
#define GAME_TITRATE_DROP_CENTI_ML 20U
#define GAME_TITRATE_DROP_PERIOD_MS 100U

typedef enum {
    GAME_WAIT_START,
    GAME_WAIT_RELEASE,
    GAME_POUR_READY,
    GAME_POURING,
    GAME_STIR,
    GAME_HEAT,
    GAME_TITRATE,
    GAME_RESULT
} GameState;

typedef enum { GAME_BUTTON_NONE, GAME_BUTTON_PRESS, GAME_BUTTON_RELEASE } GameButton;
typedef enum {
    GAME_FAIL_NONE,
    GAME_FAIL_AMOUNT,
    GAME_FAIL_POUR_TIMEOUT,
    GAME_FAIL_STIR,
    GAME_FAIL_STIR_TIMEOUT,
    GAME_FAIL_HEAT_TIMEOUT,
    GAME_FAIL_TITRATE_EARLY,
    GAME_FAIL_TITRATE_OVER,
    GAME_FAIL_CANCEL
} GameFailure;
typedef enum {
    GAME_BUTTON_ID_NONE,
    GAME_BUTTON_ID_START,
    GAME_BUTTON_ID_POUR,
    GAME_BUTTON_ID_SKILL,
    GAME_BUTTON_ID_CANCEL
} GameButtonId;

typedef enum { GAME_STEP_POUR, GAME_STEP_STIR, GAME_STEP_HEAT, GAME_STEP_TITRATE } GameStepType;
typedef enum { GAME_STEP_RUNNING, GAME_STEP_DONE, GAME_STEP_FAILED } GameStepResult;
typedef enum { GAME_STIR_NORMAL, GAME_STIR_REVERSE, GAME_STIR_DOUBLE } GameStirPattern;
typedef enum { GAME_HEAT_SMOOTH, GAME_HEAT_DART, GAME_HEAT_FAST } GameHeatPattern;
typedef enum { GAME_INDICATOR_CLEAR, GAME_INDICATOR_LIGHT_PINK, GAME_INDICATOR_DARK_PINK } GameIndicatorColor;

typedef struct {
    GameStepType type;
    union {
        struct { uint8_t ingredient; uint16_t flow_mg_per_ms; uint32_t target_mg; } pour;
        struct { uint8_t skill_checks; GameStirPattern pattern; } stir;
        struct { GameHeatPattern pattern; } heat;
        struct { uint16_t endpoint_min_centi_ml; uint16_t endpoint_max_centi_ml; } titrate;
    } config;
} GameStep;

/* target_mg is the nominal ingredient total; individual POUR steps own their
 * targets and may repeat an ingredient. Recipe steps are immutable data.
 */
typedef struct {
    const char *name;
    const char *product_name;
    const char *ingredient_names[2];
    const char *titrant_name;
    uint32_t target_mg[2];
    GameStep steps[GAME_MAX_STEPS];
    uint8_t step_count;
} GameRecipe;

typedef struct { uint32_t rounds; uint32_t successes; uint32_t high_score; } GameStats;

/* Inputs are timestamped, debounced main-loop events. ADC is 0..4095; vibration
 * is the recent HW-513 pulse level from 0 to 4. adc_valid guards first startup.
 */
typedef struct {
    uint32_t now_ms;
    GameButton button;
    GameButtonId button_id;
    uint16_t adc;
    bool adc_valid;
    uint8_t vibration_level;
} GameInput;

/* Game-to-board actuator values are normalized to 0..1000, independent of
 * timer registers, polarity, and PWM period.
 */
typedef struct { uint16_t red; uint16_t green; uint16_t blue; } GameOutput;

typedef struct {
    GameState state;
    GameFailure failure;
    GameFailure step_failure;
    GameStats stats;
    uint32_t rng, last_ms, stage_ms, press_ms, poured_mg[2];
    uint32_t stir_work_ms, stir_decay_remainder, heat_work_ms, heat_penalty_remainder;
    uint32_t heat_gain_remainder;
    uint32_t check_at_ms, check_start_ms, heat_move_ms, heat_grace_ms;
    uint32_t score, step_scores[GAME_MAX_STEPS], step_targets_mg[GAME_MAX_STEPS];
    uint32_t target_mg[2], step_target_mg, step_poured_mg;
    uint32_t heat_out_zone_ms;
    uint32_t zone_pos_q8, zone_target_q8, pointer_pos_q8, pointer_target_q8;
    uint32_t titrate_volume_centi_ml, titrate_flash_ms, titrate_drop_elapsed_ms;
    uint32_t titrate_endpoint_centi_ml;
    uint16_t titrate_ph100;
    uint8_t recipe_index, step_index, ingredient, checks_done, step_check_count, vibration_level;
    uint16_t hits, perfects, step_hits, step_perfects, round_checks;
    uint8_t zone_start, zone2_start, zone_width, zone2_width, zone_count, pointer;
    uint8_t double_hit_mask, double_perfect_mask;
    bool check_active, cue_active, heat_move_active, titrate_pouring;
    GameIndicatorColor indicator_color;
} Game;

void Game_Init(Game *game, uint32_t seed, uint32_t now_ms);
void Game_Update(Game *game, const GameInput *input);
const GameRecipe *Game_GetRecipe(const Game *game);
const GameStep *Game_GetCurrentStep(const Game *game);
uint32_t Game_ProgressPercent(const Game *game);
const char *Game_FailureText(GameFailure failure);
const char *Game_StepTypeText(GameStepType type);

/* Pure integer-only chemistry helpers, exported so host tests can exercise the
 * titration model without any board, ADC, UART, or timer dependency.
 */
uint16_t Game_TitratePh100(uint32_t volume_centi_ml, uint32_t endpoint_centi_ml);
GameIndicatorColor Game_TitrateIndicatorForPh100(uint16_t ph100);
void Game_GetOutput(const Game *game, GameOutput *output);

#endif
