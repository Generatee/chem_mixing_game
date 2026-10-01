/* Application layer: game rules and state transitions, independent of STM32. */
#include "game.h"

/* All gameplay durations are milliseconds. Position values use Q8 fixed point
 * (256 units per terminal cell) so movement can be smooth without floats.
 */
#define CHECK_CUE_MS 180U
#define CHECK_SWEEP_MS 2400U
#define HEAT_GRACE_MS 300U
#define HEAT_ZONE_WIDTH 9U
#define HEAT_ZONE_DELAY_MIN_MS 1000U
#define HEAT_ZONE_DELAY_RANGE_MS 1001U
#define HEAT_ZONE_SPEED_PIXELS_PER_SEC 32U
#define HEAT_POINTER_SPEED_PIXELS_PER_SEC 180U
#define POSITION_Q8_SCALE 256U
static const GameRecipe recipes[] = {
    {"Azure", {10000U, 5000U}},
    {"Amber", {15000U, 10000U}},
    {"Jade", {5000U, 12000U}},
    {"Violet", {20000U, 8000U}}};

static uint32_t random_next(Game *g)
{
    /* Small xorshift PRNG for recipe/check placement; this is game randomness,
     * not a security function. Hardware timing changes the round seed.
     */
    g->rng ^= g->rng << 13U;
    g->rng ^= g->rng >> 17U;
    g->rng ^= g->rng << 5U;
    return g->rng;
}
static uint32_t limited_add(uint32_t a, uint32_t b, uint32_t limit)
{
    /* Saturate before adding so long elapsed intervals cannot wrap progress. */
    return (b >= (limit - a)) ? limit : (a + b);
}
static uint32_t approach_u32(uint32_t current, uint32_t target, uint32_t step)
{
    /* Move toward a target by a bounded step, stopping exactly at the target. */
    uint32_t distance;
    if (current < target)
    {
        distance = target - current;
        return (step >= distance) ? target : (current + step);
    }
    if (current > target)
    {
        distance = current - target;
        return (step >= distance) ? target : (current - step);
    }
    return current;
}
static uint32_t position_step_q8(uint32_t pixels_per_sec, uint32_t dt)
{
    /* Convert cells/second and elapsed ms into Q8 position units. */
    uint64_t scaled = (uint64_t)pixels_per_sec * (uint64_t)POSITION_Q8_SCALE * (uint64_t)dt;
    uint64_t step = scaled / 1000ULL;
    if ((step == 0ULL) && (dt != 0U))
    {
        step = 1ULL;
    }
    return (step > (uint64_t)UINT32_MAX) ? UINT32_MAX : (uint32_t)step;
}
static void finish(Game *g, GameFailure failure)
{
    const GameRecipe *r = Game_GetRecipe(g);
    uint32_t accuracy = 0U;
    uint32_t i;
    g->failure = failure;
    g->score = 0U;
    g->cue_active = false;
    g->check_active = false;
    if (failure == GAME_FAIL_NONE)
    {
        /* Score only successful rounds; failure always leaves score at zero. */
        for (i = 0U; i < 2U; ++i)
        {
            uint32_t actual = g->poured_mg[i];
            uint32_t target = r->target_mg[i];
            uint32_t error = (actual > target) ? actual - target : target - actual;
            accuracy += 100U - ((error * 100U) / target);
        }
        /* Provisional 1000-point scale: pour 400, stir 300, heat 300. */
        g->score = (accuracy * 2U) + ((uint32_t)g->hits * 60U) + ((uint32_t)g->perfects * 40U) + 200U;
        if (g->stage_ms < GAME_HEAT_LIMIT_MS)
        {
            g->score += ((GAME_HEAT_LIMIT_MS - g->stage_ms) * 100U) / (GAME_HEAT_LIMIT_MS - GAME_HEAT_GOAL_MS);
        }
        g->stats.successes = limited_add(g->stats.successes, 1U, UINT32_MAX);
        if (g->score > g->stats.high_score)
        {
            g->stats.high_score = g->score;
        }
    }
    g->stats.rounds = limited_add(g->stats.rounds, 1U, UINT32_MAX);
    g->state = GAME_RESULT;
}
static void schedule_check(Game *g)
{
    /* A skill check appears 1–2 s after the previous one; cue and sweep timing
     * begin later in update_stir().
     */
    g->check_at_ms = g->stage_ms + 1000U + (random_next(g) % 1001U);
    g->zone_width = HEAT_ZONE_WIDTH;
    g->zone_start = (uint8_t)(8U + (random_next(g) % 36U));
}
static uint8_t random_heat_zone_start(Game *g)
{
    const uint32_t max_start = GAME_BAR_WIDTH - HEAT_ZONE_WIDTH;
    return (uint8_t)(random_next(g) % (max_start + 1U));
}
static void schedule_heat_zone(Game *g)
{
    uint8_t next = random_heat_zone_start(g);
    const uint8_t max_start = (uint8_t)(GAME_BAR_WIDTH - HEAT_ZONE_WIDTH);
    /* Avoid a no-op target so every scheduled change can be observed. */
    if (next == (uint8_t)(g->zone_target_q8 / POSITION_Q8_SCALE))
    {
        next = (next >= max_start) ? 0U : (uint8_t)(next + 1U);
    }
    g->zone_target_q8 = (uint32_t)next * POSITION_Q8_SCALE;
    g->heat_move_ms = g->stage_ms + 1000U + (random_next(g) % 1001U);
    g->heat_grace_ms = g->stage_ms + HEAT_GRACE_MS;
}
static void init_heat_zone(Game *g)
{
    uint8_t start = random_heat_zone_start(g);
    g->zone_width = HEAT_ZONE_WIDTH;
    g->zone_start = start;
    g->zone_target_q8 = (uint32_t)start * POSITION_Q8_SCALE;
    g->zone_pos_q8 = g->zone_target_q8;
    g->heat_move_ms = g->stage_ms + HEAT_ZONE_DELAY_MIN_MS + (random_next(g) % HEAT_ZONE_DELAY_RANGE_MS);
    g->heat_grace_ms = g->stage_ms + HEAT_GRACE_MS;
}
static void update_heat_zone_position(Game *g, uint32_t dt)
{
    uint32_t step = position_step_q8(HEAT_ZONE_SPEED_PIXELS_PER_SEC, dt);
    uint32_t max_start = GAME_BAR_WIDTH - HEAT_ZONE_WIDTH;
    uint32_t position;
    /* Keep the fractional position internally; round only for terminal output. */
    g->zone_pos_q8 = approach_u32(g->zone_pos_q8, g->zone_target_q8, step);
    position = (g->zone_pos_q8 + (POSITION_Q8_SCALE / 2U)) / POSITION_Q8_SCALE;
    if (position > max_start)
    {
        position = max_start;
    }
    g->zone_start = (uint8_t)position;
}
static void update_heat_pointer(Game *g, const GameInput *in, uint32_t dt)
{
    uint32_t adc;
    uint32_t target;
    uint32_t position;
    /* ADC gives a target position. Slew the displayed pointer toward it rather
     * than jumping to every raw potentiometer sample.
     */
    if (in->adc_valid)
    {
        adc = (in->adc > 4095U) ? 4095U : (uint32_t)in->adc;
        /* The physical potentiometer is mounted opposite to the terminal bar,
         * so invert ADC before mapping it to a position. Slew remains smooth.
         */
        target = ((4095U - adc)
            * ((GAME_BAR_WIDTH - 1U) * POSITION_Q8_SCALE)) / 4095U;
        g->pointer_target_q8 = target;
    }
    g->pointer_pos_q8 = approach_u32(g->pointer_pos_q8,
                                     g->pointer_target_q8,
                                     position_step_q8(HEAT_POINTER_SPEED_PIXELS_PER_SEC, dt));
    position = (g->pointer_pos_q8 + (POSITION_Q8_SCALE / 2U)) / POSITION_Q8_SCALE;
    if (position >= GAME_BAR_WIDTH)
    {
        position = GAME_BAR_WIDTH - 1U;
    }
    g->pointer = (uint8_t)position;
}
static bool in_zone(const Game *g)
{
    uint32_t pointer_q8;
    uint32_t zone_q8;
    /* Compare in fixed point during HEAT so rounding cannot fake a hit at an
     * edge; skill checks use their integer terminal-cell positions.
     */
    if (g->state == GAME_HEAT)
    {
        pointer_q8 = g->pointer_pos_q8;
        zone_q8 = g->zone_pos_q8;
    }
    else
    {
        pointer_q8 = (uint32_t)g->pointer * POSITION_Q8_SCALE;
        zone_q8 = (uint32_t)g->zone_start * POSITION_Q8_SCALE;
    }
    return (pointer_q8 >= zone_q8) && (pointer_q8 < (zone_q8 + ((uint32_t)g->zone_width * POSITION_Q8_SCALE)));
}
static bool button_event(const GameInput *in, GameButtonId id, GameButton event)
{
    return (in->button_id == id) && (in->button == event);
}
void Game_Init(Game *g, uint32_t seed, uint32_t now_ms)
{
    *g = (Game){0};
    g->state = GAME_WAIT_START;
    g->rng = (seed == 0U) ? 1U : seed;
    g->last_ms = now_ms;
}
const GameRecipe *Game_GetRecipe(const Game *g)
{
    return &recipes[g->recipe_index];
}
static void begin_round(Game *g, uint32_t now_ms)
{
    /* Reset round state but preserve session statistics until power/reset. */
    GameStats saved = g->stats;
    uint32_t seed = random_next(g) ^ now_ms;
    Game_Init(g, seed, now_ms);
    g->stats = saved;
    g->recipe_index = (uint8_t)(random_next(g) % 4U);
    g->state = GAME_WAIT_RELEASE;
}
static void update_pour(Game *g, const GameInput *in)
{
    uint32_t held = in->now_ms - g->press_ms;
    uint32_t target = Game_GetRecipe(g)->target_mg[g->ingredient];
    if (held >= GAME_POUR_LIMIT_MS)
    {
        finish(g, GAME_FAIL_POUR_TIMEOUT);
    }
    else
    {
        /* One press duration models flow at 10 mg/ms (10 g/s). The release
         * event commits this ingredient exactly once.
         */
        g->poured_mg[g->ingredient] = held * 10U;
        if (button_event(in, GAME_BUTTON_ID_POUR, GAME_BUTTON_RELEASE))
        {
            uint32_t amount = g->poured_mg[g->ingredient];
            uint32_t error = (amount > target) ? amount - target : target - amount;
            if (error > (target / 2U))
            {
                finish(g, GAME_FAIL_AMOUNT);
            }
            else if (g->ingredient == 0U)
            {
                g->ingredient = 1U;
                g->state = GAME_POUR_READY;
            }
            else
            {
                g->state = GAME_STIR;
                g->stage_ms = 0U;
                schedule_check(g);
            }
        }
    }
}
static void update_stir(Game *g, const GameInput *in, uint32_t dt)
{
    g->stage_ms = limited_add(g->stage_ms, dt, UINT32_MAX);
    g->vibration_level = (in->vibration_level > 4U)
                             ? 4U
                             : in->vibration_level;
    /* The board derives 0..4 from recent sensor pulses: shake adds work in
     * proportion to that level; silence removes work at only 10% of real time.
     */
    if (g->vibration_level > 0U)
    {
        uint32_t headroom = GAME_STIR_GOAL_MS - g->stir_work_ms;
        uint32_t units_to_goal = (headroom + g->vibration_level - 1U) / g->vibration_level;
        if (dt >= units_to_goal)
        {
            g->stir_work_ms = GAME_STIR_GOAL_MS;
        }
        else
        {
            g->stir_work_ms += dt * (uint32_t)g->vibration_level;
        }
        g->stir_decay_remainder = 0U;
    }
    else
    {
        /* Carry the fractional 10% loss forward so frequent 10 ms updates do
         * not round the slow decay down to zero.
         */
        uint32_t loss = dt / 10U;
        uint32_t remainder = (dt % 10U) + g->stir_decay_remainder;
        loss += remainder / 10U;
        g->stir_decay_remainder = remainder % 10U;
        g->stir_work_ms = (g->stir_work_ms > loss)
                              ? g->stir_work_ms - loss
                              : 0U;
    }
    if ((!g->check_active) && (g->checks_done < GAME_SKILL_COUNT) && (g->stage_ms >= g->check_at_ms))
    {
        g->check_active = true;
        g->check_start_ms = g->stage_ms;
    }
    if (g->check_active)
    {
        uint32_t age = g->stage_ms - g->check_start_ms;
        /* Sound early, leave a quiet reaction interval, then reveal/move the
         * target. A skill button press before the sweep starts is ignored.
         */
        g->cue_active = age < CHECK_CUE_MS;
        if (age >= GAME_SKILL_START_DELAY_MS)
        {
            uint32_t sweep = age - GAME_SKILL_START_DELAY_MS;
            bool expired = sweep >= CHECK_SWEEP_MS;
            g->pointer = expired ? (GAME_BAR_WIDTH - 1U)
                                 : (uint8_t)((sweep * GAME_BAR_WIDTH) / CHECK_SWEEP_MS);
            if (expired || button_event(in, GAME_BUTTON_ID_SKILL, GAME_BUTTON_PRESS))
            {
                if ((!expired) && in_zone(g))
                {
                    uint32_t offset = (uint32_t)g->pointer - g->zone_start;
                    bool perfect = (offset >= 3U) && (offset <= 5U);
                    ++g->hits;
                    if (perfect)
                    {
                        ++g->perfects;
                    }
                    g->stir_work_ms = limited_add(g->stir_work_ms,
                                                  perfect ? 3000U : 1500U, GAME_STIR_GOAL_MS);
                }
                else
                {
                    g->stir_work_ms = (g->stir_work_ms > 2000U)
                                          ? g->stir_work_ms - 2000U
                                          : 0U;
                }
                ++g->checks_done;
                g->check_active = false;
                g->cue_active = false;
                schedule_check(g);
            }
        }
    }
    if ((g->stir_work_ms == GAME_STIR_GOAL_MS) && (g->checks_done == GAME_SKILL_COUNT))
    {
        if (g->hits == 0U)
        {
            finish(g, GAME_FAIL_STIR);
        }
        else
        {
            g->state = GAME_HEAT;
            g->stage_ms = 0U;
            init_heat_zone(g);
        }
    }
    else if (g->stage_ms >= GAME_STIR_LIMIT_MS)
    {
        finish(g, GAME_FAIL_STIR_TIMEOUT);
    }
}
static void update_heat(Game *g, const GameInput *in, uint32_t dt)
{
    /* Move both displayed positions by a bounded amount per sample. This
     * prevents a new random target or a noisy ADC sample from teleporting
     * either marker across the bar. */
    uint32_t old_stage = g->stage_ms;
    g->stage_ms = limited_add(g->stage_ms, dt, GAME_HEAT_LIMIT_MS);
    dt = g->stage_ms - old_stage;
    update_heat_zone_position(g, dt);
    update_heat_pointer(g, in, dt);
    /* Progress accumulates only while the live ADC pointer is inside the
     * moving zone. Leaving it drains progress at half speed after a short grace.
     */
    if (in->adc_valid && in_zone(g))
    {
        /* In-zone progress advances at 2x elapsed time; off-zone decay below
         * is unchanged so good control feels more rewarding.
         */
        g->heat_work_ms = limited_add(g->heat_work_ms,
            dt * GAME_HEAT_PROGRESS_RATE, GAME_HEAT_GOAL_MS);
    }
    else if (g->stage_ms > g->heat_grace_ms)
    {
        uint32_t penalty_dt = (old_stage < g->heat_grace_ms)
                                  ? g->stage_ms - g->heat_grace_ms
                                  : dt;
        uint32_t total = penalty_dt + g->heat_penalty_remainder;
        uint32_t loss = total / 2U;
        g->heat_penalty_remainder = total % 2U;
        g->heat_work_ms = (g->heat_work_ms > loss) ? g->heat_work_ms - loss : 0U;
    }
    if (g->heat_work_ms == GAME_HEAT_GOAL_MS)
    {
        finish(g, GAME_FAIL_NONE);
    }
    else if (g->stage_ms == GAME_HEAT_LIMIT_MS)
    {
        finish(g, GAME_FAIL_HEAT_TIMEOUT);
    }
    else if (g->stage_ms >= g->heat_move_ms)
    {
        schedule_heat_zone(g);
    }
}
void Game_Update(Game *g, const GameInput *in)
{
    /* The main loop calls this for each chronological sample. State handlers
     * consume edges and elapsed time; no game logic waits or polls hardware.
     */
    uint32_t dt = in->now_ms - g->last_ms; /* unsigned subtraction handles tick wrap */
    g->last_ms = in->now_ms;
    switch (g->state)
    {
    case GAME_WAIT_START:
    case GAME_RESULT:
        if (button_event(in, GAME_BUTTON_ID_START, GAME_BUTTON_PRESS))
        {
            begin_round(g, in->now_ms);
        }
        break;
    case GAME_WAIT_RELEASE:
        if (button_event(in, GAME_BUTTON_ID_START, GAME_BUTTON_RELEASE))
        {
            g->state = GAME_POUR_READY;
        }
        else if (button_event(in, GAME_BUTTON_ID_POUR, GAME_BUTTON_PRESS))
        {
            /* A start-button release can be missed by a shield or occur
             * later than the pour press. The pour button is still a valid
             * edge here, so do not make the player wait for that unrelated
             * release event before starting the timed pour. */
            g->press_ms = in->now_ms;
            g->state = GAME_POURING;
        }
        else if (button_event(in, GAME_BUTTON_ID_CANCEL, GAME_BUTTON_PRESS))
        {
            finish(g, GAME_FAIL_CANCEL);
        }
        break;
    case GAME_POUR_READY:
        if (button_event(in, GAME_BUTTON_ID_POUR, GAME_BUTTON_PRESS))
        {
            g->press_ms = in->now_ms;
            g->state = GAME_POURING;
        }
        else if (button_event(in, GAME_BUTTON_ID_CANCEL, GAME_BUTTON_PRESS))
        {
            finish(g, GAME_FAIL_CANCEL);
        }
        break;
    case GAME_POURING:
        if (button_event(in, GAME_BUTTON_ID_CANCEL, GAME_BUTTON_PRESS))
        {
            finish(g, GAME_FAIL_CANCEL);
        }
        else
        {
            update_pour(g, in);
        }
        break;
    case GAME_STIR:
        if (button_event(in, GAME_BUTTON_ID_CANCEL, GAME_BUTTON_PRESS))
        {
            finish(g, GAME_FAIL_CANCEL);
        }
        else
        {
            update_stir(g, in, dt);
        }
        break;
    case GAME_HEAT:
        if (button_event(in, GAME_BUTTON_ID_CANCEL, GAME_BUTTON_PRESS))
        {
            finish(g, GAME_FAIL_CANCEL);
        }
        else
        {
            update_heat(g, in, dt);
        }
        break;
    default:
        break;
    }
}
uint32_t Game_ProgressPercent(const Game *g)
{
    uint32_t result = 0U;
    if (g->state == GAME_STIR)
    {
        result = (g->stir_work_ms * 100U) / GAME_STIR_GOAL_MS;
        /* Do not display a completed bar until all mandatory checks are done. */
        if ((result == 100U) && (g->checks_done < GAME_SKILL_COUNT))
        {
            result = 99U;
        }
    }
    else if (g->state == GAME_HEAT)
    {
        result = (g->heat_work_ms * 100U) / GAME_HEAT_GOAL_MS;
    }
    return result;
}
const char *Game_FailureText(GameFailure failure)
{
    const char *text;
    switch (failure)
    {
    case GAME_FAIL_NONE:
        text = "SUCCESS";
        break;
    case GAME_FAIL_AMOUNT:
        text = "FAIL: ingredient error exceeds 50%";
        break;
    case GAME_FAIL_POUR_TIMEOUT:
        text = "FAIL: pour time limit";
        break;
    case GAME_FAIL_STIR:
        text = "FAIL: all skill checks missed";
        break;
    case GAME_FAIL_STIR_TIMEOUT:
        text = "FAIL: stirring time limit";
        break;
    case GAME_FAIL_HEAT_TIMEOUT:
        text = "FAIL: heating time limit";
        break;
    case GAME_FAIL_CANCEL:
        text = "FAIL: round cancelled";
        break;
    default:
        text = "Unknown result";
        break;
    }
    return text;
}
