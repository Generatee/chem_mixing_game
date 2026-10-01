#ifndef GAME_H
#define GAME_H

#include <stdbool.h>
#include <stdint.h>

#define GAME_BAR_WIDTH 60U               /* Number of terminal cells per bar. */
#define GAME_SKILL_COUNT 3U              /* Required skill checks per round. */
#define GAME_SKILL_START_DELAY_MS 700U
#define GAME_POUR_LIMIT_MS 10000U
#define GAME_STIR_GOAL_MS 30000U
#define GAME_STIR_LIMIT_MS 60000U
#define GAME_HEAT_GOAL_MS 15000U
#define GAME_HEAT_LIMIT_MS 45000U
#define GAME_HEAT_PROGRESS_RATE 2U /* In-zone progress units per elapsed ms. */

typedef enum { GAME_WAIT_START, GAME_WAIT_RELEASE, GAME_POUR_READY,
    GAME_POURING, GAME_STIR, GAME_HEAT, GAME_RESULT } GameState;
typedef enum { GAME_BUTTON_NONE, GAME_BUTTON_PRESS, GAME_BUTTON_RELEASE } GameButton;
typedef enum { GAME_FAIL_NONE, GAME_FAIL_AMOUNT, GAME_FAIL_POUR_TIMEOUT,
    GAME_FAIL_STIR, GAME_FAIL_STIR_TIMEOUT, GAME_FAIL_HEAT_TIMEOUT,
    GAME_FAIL_CANCEL } GameFailure;
typedef enum { GAME_BUTTON_ID_NONE, GAME_BUTTON_ID_START,
    GAME_BUTTON_ID_POUR, GAME_BUTTON_ID_SKILL, GAME_BUTTON_ID_CANCEL } GameButtonId;
/* target_mg[0] is ingredient A and target_mg[1] is ingredient B; units are mg. */
typedef struct { const char *name; uint32_t target_mg[2]; } GameRecipe;
/* These counters live for one powered session and survive round restarts. */
typedef struct { uint32_t rounds; uint32_t successes; uint32_t high_score; } GameStats;
/* Inputs are debounced, chronological, main-loop events, never raw ISR calls.
 * ADC is normalized to 0..4095; vibration_level is a recent-pulse estimate
 * from 0 to 4, not a calibrated acceleration measurement.
 * adc_valid=false until a real sample arrives.
 * Call at least every 10 ms, using the original timestamp for button events.
 */
typedef struct {
    /* now_ms is the sample's original board timestamp, not UART processing time. */
    uint32_t now_ms;
    GameButton button;
    GameButtonId button_id;
    uint16_t adc;
    bool adc_valid;
    uint8_t vibration_level;
} GameInput;
typedef struct {
    GameState state;
    GameFailure failure;
    GameStats stats;
    /* Shared timebase is ms; poured_mg[] and work fields use mg and ms. */
    uint32_t rng, last_ms, stage_ms, press_ms, poured_mg[2];
    uint32_t stir_work_ms, stir_decay_remainder, heat_work_ms, heat_penalty_remainder;
    uint32_t check_at_ms, check_start_ms, heat_move_ms, heat_grace_ms;
    uint32_t score;
    /* Fixed-point positions keep the heat zone and ADC pointer smooth while
     * the public byte positions remain convenient for rendering/tests. */
    uint32_t zone_pos_q8, zone_target_q8;       /* Q8 terminal-cell positions. */
    uint32_t pointer_pos_q8, pointer_target_q8;
    uint8_t recipe_index, ingredient, checks_done, hits, perfects, vibration_level;
    uint8_t zone_start, zone_width, pointer;    /* Rounded positions for display. */
    bool check_active, cue_active;
} Game;

/* Initialize a new session. Game_Update() advances the state machine using
 * one timestamped sample; it never reads peripherals or blocks for time.
 */
void Game_Init(Game *game, uint32_t seed, uint32_t now_ms);
void Game_Update(Game *game, const GameInput *input);
const GameRecipe *Game_GetRecipe(const Game *game);
uint32_t Game_ProgressPercent(const Game *game);
const char *Game_FailureText(GameFailure failure);
#endif
