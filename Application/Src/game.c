/* Application rules and recipe runner; this file is independent of STM32. */
#include "game.h"
#include <stddef.h>

#define CHECK_CUE_MS 180U
#define CHECK_SWEEP_MS 2400U
#define CHECK_ZONE_WIDTH 9U
/* 13 cells at 25 cells/s leaves at least about 0.5 s after the pointer starts. */
#define CHECK_REACTION_CELLS 13U
#define HEAT_GRACE_MS 300U
#define HEAT_ZONE_WIDTH 9U
#define HEAT_ZONE_SPEED_PIXELS_PER_SEC 32U
#define HEAT_FAST_ZONE_WIDTH 11U
#define HEAT_FAST_ZONE_SPEED_PIXELS_PER_SEC 60U
#define HEAT_FAST_MOVE_MIN_MS 1100U
#define HEAT_FAST_MOVE_RANGE_MS 501U
#define HEAT_FAST_GRACE_MS 500U
#define HEAT_POINTER_SPEED_PIXELS_PER_SEC 180U
#define HEAT_DART_GAIN_NUMERATOR 7U
#define HEAT_DART_GAIN_DENOMINATOR 4U
#define POSITION_Q8_SCALE 256U
#define TITRATE_MAX_OVER_DROPS 5U
#define TITRATE_FLASH_MAX_MS 2400U
/* Preserve the indicator's one-drop overshoot behavior at shorter endpoints. */
#define TITRATE_PH_POST_ENDPOINT_REFERENCE_CENTI_ML 2000U

#define STEP_POUR(ingredient_, flow_, target_) \
    { .type = GAME_STEP_POUR, .config.pour = { (ingredient_), (flow_), (target_) } }
#define STEP_STIR(checks_, pattern_) \
    { .type = GAME_STEP_STIR, .config.stir = { (checks_), (pattern_) } }
#define STEP_HEAT(pattern_) \
    { .type = GAME_STEP_HEAT, .config.heat = { (pattern_) } }
#define STEP_TITRATE(min_, max_) \
    { .type = GAME_STEP_TITRATE, .config.titrate = { (min_), (max_) } }

static const GameRecipe recipes[] = {
    {
        .name = "Azure", .product_name = "Copper(II) sulfate solution",
        .ingredient_names = {"Distilled water", "Copper(II) sulfate"},
        .titrant_name = NULL, .target_mg = {10000U, 5000U},
        .steps = { STEP_POUR(0U, 10U, 10000U), STEP_POUR(1U, 10U, 5000U),
                   STEP_STIR(3U, GAME_STIR_NORMAL), STEP_HEAT(GAME_HEAT_SMOOTH) },
        .step_count = 4U
    },
    {
        .name = "Amber", .product_name = "Glycerol solution",
        .ingredient_names = {"Distilled water", "Glycerol"},
        .titrant_name = NULL, .target_mg = {15000U, 10000U},
        .steps = { STEP_POUR(0U, 10U, 15000U), STEP_STIR(3U, GAME_STIR_REVERSE),
                   STEP_POUR(1U, 4U, 10000U), STEP_HEAT(GAME_HEAT_DART) },
        .step_count = 4U
    },
    {
        .name = "Jade", .product_name = "Sodium chloride solution",
        .ingredient_names = {"Dilute HCl", NULL},
        .titrant_name = "NaOH solution", .target_mg = {5000U, 0U},
        .steps = { STEP_POUR(0U, 10U, 5000U), STEP_TITRATE(600U, 1000U),
                   STEP_STIR(3U, GAME_STIR_NORMAL) },
        .step_count = 3U
    },
    {
        .name = "Violet", .product_name = "Potassium chloride solution",
        .ingredient_names = {"Dilute HCl", NULL},
        .titrant_name = "KOH solution", .target_mg = {20000U, 0U},
        .steps = { STEP_POUR(0U, 10U, 20000U), STEP_TITRATE(600U, 1000U),
                   STEP_HEAT(GAME_HEAT_FAST), STEP_STIR(3U, GAME_STIR_DOUBLE) },
        .step_count = 4U
    }
};

static uint32_t random_next(Game *g)
{
    /* Xorshift is sufficient for varying a game round; it is not cryptographic. */
    g->rng ^= g->rng << 13U;
    g->rng ^= g->rng >> 17U;
    g->rng ^= g->rng << 5U;
    return g->rng;
}

static uint32_t limited_add(uint32_t a, uint32_t b, uint32_t limit)
{
    return (b >= (limit - a)) ? limit : (a + b);
}

static uint32_t approach_u32(uint32_t current, uint32_t target, uint32_t step)
{
    uint32_t distance;
    if (current < target) {
        distance = target - current;
        return (step >= distance) ? target : (current + step);
    }
    if (current > target) {
        distance = current - target;
        return (step >= distance) ? target : (current - step);
    }
    return current;
}

static uint32_t position_step_q8(uint32_t cells_per_sec, uint32_t dt)
{
    uint64_t scaled = (uint64_t)cells_per_sec * (uint64_t)POSITION_Q8_SCALE * (uint64_t)dt;
    uint64_t step = scaled / 1000ULL;
    if ((step == 0ULL) && (dt != 0U)) { step = 1ULL; }
    return (step > (uint64_t)UINT32_MAX) ? UINT32_MAX : (uint32_t)step;
}

static bool button_event(const GameInput *in, GameButtonId id, GameButton event)
{
    return (in->button_id == id) && (in->button == event);
}

const GameRecipe *Game_GetRecipe(const Game *g)
{
    return &recipes[g->recipe_index % (uint8_t)(sizeof(recipes) / sizeof(recipes[0]))];
}

const GameStep *Game_GetCurrentStep(const Game *g)
{
    const GameRecipe *recipe = Game_GetRecipe(g);
    if (g->step_index >= recipe->step_count) { return &recipe->steps[0]; }
    return &recipe->steps[g->step_index];
}

const char *Game_StepTypeText(GameStepType type)
{
    switch (type) {
    case GAME_STEP_POUR: return "POUR";
    case GAME_STEP_STIR: return "STIR";
    case GAME_STEP_HEAT: return "HEAT";
    case GAME_STEP_TITRATE: return "TITRATE";
    default: return "?";
    }
}

static uint32_t random_pour_target(Game *g, uint32_t nominal_mg)
{
    uint32_t percent = 80U + (random_next(g) % 41U);
    uint64_t varied = ((uint64_t)nominal_mg * (uint64_t)percent) / 100ULL;
    return (varied == 0ULL) ? 1U : (uint32_t)varied;
}

static uint8_t random_zone_start(Game *g, uint8_t width)
{
    const uint32_t max_start = GAME_BAR_WIDTH - width;
    return (uint8_t)(random_next(g) % (max_start + 1U));
}

static void schedule_skill_check(Game *g)
{
    const GameStep *step = Game_GetCurrentStep(g);
    uint32_t first_start = (step->config.stir.pattern == GAME_STIR_REVERSE)
        ? 0U : CHECK_REACTION_CELLS;
    uint32_t last_start = GAME_BAR_WIDTH - CHECK_ZONE_WIDTH
        - ((step->config.stir.pattern == GAME_STIR_REVERSE) ? CHECK_REACTION_CELLS : 0U);
    uint32_t choices = last_start - first_start + 1U;
    g->check_at_ms = g->stage_ms + 1000U + (random_next(g) % 1001U);
    g->zone_width = CHECK_ZONE_WIDTH;
    g->zone_start = (uint8_t)(first_start + (random_next(g) % choices));
    g->zone2_width = CHECK_ZONE_WIDTH;
    g->zone2_start = g->zone_start;
    if (g->zone_count > 1U) {
        uint32_t candidate;
        uint32_t attempts = 0U;
        do {
            candidate = first_start + (random_next(g) % choices);
            ++attempts;
        } while ((attempts < 100U)
                 && !((candidate + CHECK_ZONE_WIDTH <= g->zone_start)
                      || (g->zone_start + CHECK_ZONE_WIDTH <= candidate)));
        if ((candidate + CHECK_ZONE_WIDTH <= g->zone_start)
            || (g->zone_start + CHECK_ZONE_WIDTH <= candidate)) {
            g->zone2_start = (uint8_t)candidate;
        } else {
            g->zone2_start = (uint8_t)((g->zone_start <= ((first_start + last_start) / 2U))
                ? last_start : first_start);
        }
    }
    g->double_hit_mask = 0U;
    g->double_perfect_mask = 0U;
}

static void begin_heat_motion(Game *g)
{
    const GameStep *step = Game_GetCurrentStep(g);
    uint32_t delay_min = 1000U;
    uint32_t delay_range = 1001U;
    uint8_t width = (step->config.heat.pattern == GAME_HEAT_FAST)
        ? HEAT_FAST_ZONE_WIDTH : HEAT_ZONE_WIDTH;
    uint8_t start = random_zone_start(g, width);
    if (step->config.heat.pattern == GAME_HEAT_DART) {
        delay_min = 1800U;
        delay_range = 801U;
    } else if (step->config.heat.pattern == GAME_HEAT_FAST) {
        delay_min = HEAT_FAST_MOVE_MIN_MS;
        delay_range = HEAT_FAST_MOVE_RANGE_MS;
    }
    g->zone_width = width;
    g->zone_start = start;
    g->zone_pos_q8 = (uint32_t)start * POSITION_Q8_SCALE;
    g->zone_target_q8 = g->zone_pos_q8;
    g->heat_move_active = false;
    g->heat_move_ms = g->stage_ms + delay_min + (random_next(g) % delay_range);
    g->heat_grace_ms = g->stage_ms
        + ((step->config.heat.pattern == GAME_HEAT_FAST) ? HEAT_FAST_GRACE_MS : HEAT_GRACE_MS);
}

static void begin_current_step(Game *g)
{
    const GameStep *step = Game_GetCurrentStep(g);
    g->stage_ms = 0U;
    g->score = 0U;
    g->step_failure = GAME_FAIL_NONE;
    g->step_poured_mg = 0U;
    g->cue_active = false;
    g->check_active = false;
    g->checks_done = 0U;
    g->step_hits = 0U;
    g->step_perfects = 0U;
    g->heat_work_ms = 0U;
    g->heat_penalty_remainder = 0U;
    g->heat_gain_remainder = 0U;
    g->heat_out_zone_ms = 0U;
    g->titrate_volume_centi_ml = 0U;
    g->titrate_flash_ms = 0U;
    g->titrate_drop_elapsed_ms = 0U;
    g->titrate_pouring = false;
    g->titrate_ph100 = 100U;
    g->indicator_color = GAME_INDICATOR_CLEAR;

    switch (step->type) {
    case GAME_STEP_POUR:
        g->ingredient = step->config.pour.ingredient;
        g->step_target_mg = g->step_targets_mg[g->step_index];
        g->state = (g->step_index == 0U) ? GAME_WAIT_RELEASE : GAME_POUR_READY;
        break;
    case GAME_STEP_STIR:
        g->state = GAME_STIR;
        g->step_check_count = (step->config.stir.skill_checks < GAME_STIR_MIN_CHECKS)
            ? GAME_STIR_MIN_CHECKS : step->config.stir.skill_checks;
        g->zone_count = (step->config.stir.pattern == GAME_STIR_DOUBLE) ? 2U : 1U;
        g->stir_work_ms = 0U;
        g->stir_decay_remainder = 0U;
        schedule_skill_check(g);
        break;
    case GAME_STEP_HEAT:
        g->state = GAME_HEAT;
        g->step_check_count = 0U;
        g->heat_work_ms = 0U;
        begin_heat_motion(g);
        break;
    case GAME_STEP_TITRATE: {
        uint32_t low = step->config.titrate.endpoint_min_centi_ml;
        uint32_t high = step->config.titrate.endpoint_max_centi_ml;
        uint32_t first_target;
        uint32_t last_target;
        g->state = GAME_TITRATE;
        g->step_check_count = 0U;
        if (high < low) { high = low; }
        /* Whole-mL endpoints remain reachable with the 0.20 mL drip interval. */
        first_target = (low + 99U) / 100U;
        last_target = high / 100U;
        if (last_target < first_target) { last_target = first_target; }
        g->titrate_endpoint_centi_ml = (first_target
            + (random_next(g) % (last_target - first_target + 1U))) * 100U;
        break;
    }
    default:
        g->state = GAME_WAIT_START;
        break;
    }
}

static void finish_round(Game *g, GameFailure failure)
{
    const GameRecipe *recipe = Game_GetRecipe(g);
    uint32_t i;
    uint64_t total = 0ULL;
    g->failure = failure;
    g->score = 0U;
    g->cue_active = false;
    g->check_active = false;
    if (failure == GAME_FAIL_NONE) {
        for (i = 0U; i < recipe->step_count; ++i) { total += (uint64_t)g->step_scores[i]; }
        g->score = (recipe->step_count == 0U) ? 0U
            : (uint32_t)(total / (uint64_t)recipe->step_count);
        g->stats.successes = limited_add(g->stats.successes, 1U, UINT32_MAX);
        if (g->score > g->stats.high_score) { g->stats.high_score = g->score; }
    }
    g->stats.rounds = limited_add(g->stats.rounds, 1U, UINT32_MAX);
    g->state = GAME_RESULT;
}

static void complete_step(Game *g, uint32_t step_score)
{
    const GameRecipe *recipe = Game_GetRecipe(g);
    g->step_scores[g->step_index] = (step_score > 1000U) ? 1000U : step_score;
    ++g->step_index;
    if (g->step_index >= recipe->step_count) {
        finish_round(g, GAME_FAIL_NONE);
    } else {
        begin_current_step(g);
    }
}

static void begin_round(Game *g, uint32_t now_ms)
{
    GameStats saved_stats = g->stats;
    const GameRecipe *recipe;
    uint32_t i;
    uint32_t seed = random_next(g) ^ now_ms;
    Game_Init(g, seed, now_ms);
    g->stats = saved_stats;
    g->recipe_index = (uint8_t)(random_next(g) % (uint32_t)(sizeof(recipes) / sizeof(recipes[0])));
    g->step_index = 0U;
    recipe = Game_GetRecipe(g);
    for (i = 0U; i < recipe->step_count; ++i) {
        const GameStep *step = &recipe->steps[i];
        if (step->type == GAME_STEP_POUR) {
            uint8_t ingredient = step->config.pour.ingredient;
            uint32_t target = random_pour_target(g, step->config.pour.target_mg);
            g->step_targets_mg[i] = target;
            if (ingredient < 2U) { g->target_mg[ingredient] += target; }
        }
    }
    begin_current_step(g);
}

static GameStepResult update_pour(Game *g, const GameInput *in)
{
    const GameStep *step = Game_GetCurrentStep(g);
    uint32_t held_ms;
    uint64_t amount;
    uint32_t error;
    if (g->state == GAME_WAIT_RELEASE) {
        if (button_event(in, GAME_BUTTON_ID_START, GAME_BUTTON_RELEASE)) {
            g->state = GAME_POUR_READY;
        } else if (button_event(in, GAME_BUTTON_ID_POUR, GAME_BUTTON_PRESS)) {
            g->press_ms = in->now_ms;
            g->state = GAME_POURING;
        }
        return GAME_STEP_RUNNING;
    }
    if (g->state == GAME_POUR_READY) {
        if (button_event(in, GAME_BUTTON_ID_POUR, GAME_BUTTON_PRESS)) {
            g->press_ms = in->now_ms;
            g->state = GAME_POURING;
        }
        return GAME_STEP_RUNNING;
    }

    held_ms = in->now_ms - g->press_ms;
    if (held_ms >= GAME_POUR_LIMIT_MS) {
        g->step_failure = GAME_FAIL_POUR_TIMEOUT;
        return GAME_STEP_FAILED;
    }
    amount = (uint64_t)held_ms * (uint64_t)step->config.pour.flow_mg_per_ms;
    g->step_poured_mg = (amount > (uint64_t)UINT32_MAX) ? UINT32_MAX : (uint32_t)amount;
    if (!button_event(in, GAME_BUTTON_ID_POUR, GAME_BUTTON_RELEASE)) {
        return GAME_STEP_RUNNING;
    }

    if (g->ingredient < 2U) {
        g->poured_mg[g->ingredient] = limited_add(g->poured_mg[g->ingredient],
                                                  g->step_poured_mg, UINT32_MAX);
    }
    error = (g->step_poured_mg > g->step_target_mg)
        ? (g->step_poured_mg - g->step_target_mg)
        : (g->step_target_mg - g->step_poured_mg);
    if (error > (g->step_target_mg / 2U)) {
        g->step_failure = GAME_FAIL_AMOUNT;
        return GAME_STEP_FAILED;
    }
    g->score = 1000U - (uint32_t)(((uint64_t)error * 1000ULL) / g->step_target_mg);
    return GAME_STEP_DONE;
}

static bool skill_zone_hit(const Game *g, uint8_t *zone_number, bool *perfect)
{
    uint32_t pointer = g->pointer;
    uint32_t offset;
    if ((pointer >= g->zone_start) && (pointer < ((uint32_t)g->zone_start + g->zone_width))) {
        offset = pointer - g->zone_start;
        *zone_number = 0U;
        *perfect = (offset >= 3U) && (offset <= 5U);
        return true;
    }
    if ((g->zone_count > 1U) && (pointer >= g->zone2_start)
        && (pointer < ((uint32_t)g->zone2_start + g->zone2_width))) {
        offset = pointer - g->zone2_start;
        *zone_number = 1U;
        *perfect = (offset >= 3U) && (offset <= 5U);
        return true;
    }
    return false;
}

static void record_skill_check(Game *g, bool hit, bool perfect)
{
    ++g->checks_done;
    ++g->round_checks;
    if (hit) {
        ++g->hits;
        ++g->step_hits;
        if (perfect) {
            ++g->perfects;
            ++g->step_perfects;
        }
        g->stir_work_ms = limited_add(g->stir_work_ms, perfect ? 3000U : 1500U,
                                      GAME_STIR_GOAL_MS);
    } else {
        g->stir_work_ms = (g->stir_work_ms > 2000U) ? g->stir_work_ms - 2000U : 0U;
    }
    g->check_active = false;
    g->cue_active = false;
    /* Keep offering checks while stirring continues; the recipe count is
     * the minimum required to finish, not a cap on opportunities.
     */
    schedule_skill_check(g);
}

static GameStepResult update_stir(Game *g, const GameInput *in, uint32_t dt)
{
    const GameStep *step = Game_GetCurrentStep(g);
    uint32_t old_stage = g->stage_ms;
    uint32_t delay = GAME_SKILL_START_DELAY_MS;
    g->stage_ms = limited_add(g->stage_ms, dt, GAME_STIR_LIMIT_MS);
    dt = g->stage_ms - old_stage;
    g->vibration_level = (in->vibration_level > 4U) ? 4U : in->vibration_level;
    if (g->vibration_level > 0U) {
        uint64_t gain = (uint64_t)dt * (uint64_t)g->vibration_level;
        uint32_t add = (gain > (uint64_t)UINT32_MAX) ? UINT32_MAX : (uint32_t)gain;
        g->stir_work_ms = limited_add(g->stir_work_ms, add, GAME_STIR_GOAL_MS);
        g->stir_decay_remainder = 0U;
    } else {
        uint32_t loss = dt / 10U;
        uint32_t remainder = (dt % 10U) + g->stir_decay_remainder;
        loss += remainder / 10U;
        g->stir_decay_remainder = remainder % 10U;
        g->stir_work_ms = (g->stir_work_ms > loss) ? g->stir_work_ms - loss : 0U;
    }

    if ((!g->check_active) && (g->stage_ms >= g->check_at_ms)
        && !((g->stir_work_ms >= GAME_STIR_GOAL_MS)
             && (g->checks_done >= g->step_check_count))) {
        g->check_active = true;
        g->check_start_ms = g->stage_ms;
        g->double_hit_mask = 0U;
        g->double_perfect_mask = 0U;
    }
    if (g->check_active) {
        uint32_t age = g->stage_ms - g->check_start_ms;
        uint32_t sweep_age = (age >= delay) ? (age - delay) : 0U;
        bool sweep_started = age >= delay;
        bool expired = sweep_started && (sweep_age >= CHECK_SWEEP_MS);
        uint32_t forward = expired ? (GAME_BAR_WIDTH - 1U)
            : ((sweep_age * GAME_BAR_WIDTH) / CHECK_SWEEP_MS);
        bool reverse = (step->config.stir.pattern == GAME_STIR_REVERSE);
        g->pointer = (uint8_t)(reverse ? (GAME_BAR_WIDTH - 1U - forward) : forward);
        g->cue_active = (age < CHECK_CUE_MS);

        if (expired) {
            bool double_hit = (g->zone_count > 1U) && (g->double_hit_mask == 3U);
            bool double_perfect = (g->double_perfect_mask == 3U);
            record_skill_check(g, double_hit, double_hit && double_perfect);
        } else if (sweep_started
                   && button_event(in, GAME_BUTTON_ID_SKILL, GAME_BUTTON_PRESS)) {
            uint8_t zone_number = 0U;
            bool perfect = false;
            bool hit = skill_zone_hit(g, &zone_number, &perfect);
            if (g->zone_count == 1U) {
                record_skill_check(g, hit, hit && perfect);
            } else if (!hit) {
                record_skill_check(g, false, false);
            } else {
                uint8_t mask = (uint8_t)(1U << zone_number);
                g->double_hit_mask = (uint8_t)(g->double_hit_mask | mask);
                if (perfect) { g->double_perfect_mask = (uint8_t)(g->double_perfect_mask | mask); }
                if (g->double_hit_mask == 3U) {
                    record_skill_check(g, true, g->double_perfect_mask == 3U);
                }
            }
        }
    } else {
        g->cue_active = false;
    }

    if ((g->stir_work_ms >= GAME_STIR_GOAL_MS)
        && (g->checks_done >= g->step_check_count) && !g->check_active) {
        if (g->step_hits == 0U) {
            g->step_failure = GAME_FAIL_STIR;
            return GAME_STEP_FAILED;
        }
        g->score = ((uint32_t)g->step_hits * 700U) / g->checks_done
            + ((uint32_t)g->step_perfects * 300U) / g->checks_done;
        return GAME_STEP_DONE;
    }
    if (g->stage_ms >= GAME_STIR_LIMIT_MS) {
        g->step_failure = GAME_FAIL_STIR_TIMEOUT;
        return GAME_STEP_FAILED;
    }
    return GAME_STEP_RUNNING;
}

static void schedule_heat_zone(Game *g)
{
    const GameStep *step = Game_GetCurrentStep(g);
    uint32_t delay_min = 1000U;
    uint32_t delay_range = 1001U;
    uint8_t next = random_zone_start(g, g->zone_width);
    uint8_t max_start = (uint8_t)(GAME_BAR_WIDTH - g->zone_width);
    if (next == (uint8_t)(g->zone_target_q8 / POSITION_Q8_SCALE)) {
        next = (next >= max_start) ? 0U : (uint8_t)(next + 1U);
    }
    g->zone_target_q8 = (uint32_t)next * POSITION_Q8_SCALE;
    if (step->config.heat.pattern == GAME_HEAT_DART) {
        delay_min = 1800U;
        delay_range = 801U;
    } else if (step->config.heat.pattern == GAME_HEAT_FAST) {
        delay_min = HEAT_FAST_MOVE_MIN_MS;
        delay_range = HEAT_FAST_MOVE_RANGE_MS;
    }
    g->heat_move_ms = g->stage_ms + delay_min + (random_next(g) % delay_range);
    g->heat_grace_ms = g->stage_ms
        + ((step->config.heat.pattern == GAME_HEAT_FAST) ? HEAT_FAST_GRACE_MS : HEAT_GRACE_MS);
    g->heat_move_active = true;
}

static void update_heat_zone_position(Game *g, uint32_t dt)
{
    const GameStep *step = Game_GetCurrentStep(g);
    uint32_t speed = HEAT_ZONE_SPEED_PIXELS_PER_SEC;
    uint32_t max_start = GAME_BAR_WIDTH - g->zone_width;
    uint32_t position;
    if (step->config.heat.pattern == GAME_HEAT_DART) { speed = 240U; }
    else if (step->config.heat.pattern == GAME_HEAT_FAST) {
        speed = HEAT_FAST_ZONE_SPEED_PIXELS_PER_SEC;
    }
    if (g->heat_move_active) {
        g->zone_pos_q8 = approach_u32(g->zone_pos_q8, g->zone_target_q8,
                                      position_step_q8(speed, dt));
        if (g->zone_pos_q8 == g->zone_target_q8) { g->heat_move_active = false; }
    }
    position = (g->zone_pos_q8 + (POSITION_Q8_SCALE / 2U)) / POSITION_Q8_SCALE;
    if (position > max_start) { position = max_start; }
    g->zone_start = (uint8_t)position;
}

static void update_heat_pointer(Game *g, const GameInput *in, uint32_t dt)
{
    uint32_t adc;
    uint32_t position;
    if (in->adc_valid) {
        adc = (in->adc > 4095U) ? 4095U : (uint32_t)in->adc;
        /* The project potentiometer is physically reversed relative to the bar. */
        g->pointer_target_q8 = ((4095U - adc)
            * ((GAME_BAR_WIDTH - 1U) * POSITION_Q8_SCALE)) / 4095U;
    }
    g->pointer_pos_q8 = approach_u32(g->pointer_pos_q8, g->pointer_target_q8,
                                     position_step_q8(HEAT_POINTER_SPEED_PIXELS_PER_SEC, dt));
    position = (g->pointer_pos_q8 + (POSITION_Q8_SCALE / 2U)) / POSITION_Q8_SCALE;
    if (position >= GAME_BAR_WIDTH) { position = GAME_BAR_WIDTH - 1U; }
    g->pointer = (uint8_t)position;
}

static bool pointer_in_heat_zone(const Game *g)
{
    uint32_t zone_q8 = (uint32_t)g->zone_start * POSITION_Q8_SCALE;
    return (g->pointer_pos_q8 >= zone_q8)
        && (g->pointer_pos_q8 < (zone_q8 + ((uint32_t)g->zone_width * POSITION_Q8_SCALE)));
}

static GameStepResult update_heat(Game *g, const GameInput *in, uint32_t dt)
{
    const GameStep *step = Game_GetCurrentStep(g);
    uint32_t old_stage = g->stage_ms;
    uint32_t speed_score;
    g->stage_ms = limited_add(g->stage_ms, dt, GAME_HEAT_LIMIT_MS);
    dt = g->stage_ms - old_stage;
    update_heat_zone_position(g, dt);
    update_heat_pointer(g, in, dt);

    if (in->adc_valid && pointer_in_heat_zone(g)) {
        uint32_t gain = dt * GAME_HEAT_PROGRESS_RATE;
        if (step->config.heat.pattern == GAME_HEAT_DART) {
            /* Carry fractional work across samples so DART gains exactly
             * 1.75 units/ms even when sample intervals vary. */
            uint32_t scaled = dt * HEAT_DART_GAIN_NUMERATOR + g->heat_gain_remainder;
            gain = scaled / HEAT_DART_GAIN_DENOMINATOR;
            g->heat_gain_remainder = scaled % HEAT_DART_GAIN_DENOMINATOR;
        }
        g->heat_work_ms = limited_add(g->heat_work_ms, gain, GAME_HEAT_GOAL_MS);
        g->heat_out_zone_ms = 0U;
    } else {
        g->heat_out_zone_ms = limited_add(g->heat_out_zone_ms, dt, UINT32_MAX);
        if (g->stage_ms > g->heat_grace_ms) {
            uint32_t penalty_dt = (old_stage < g->heat_grace_ms)
                ? (g->stage_ms - g->heat_grace_ms) : dt;
            uint32_t total = penalty_dt + g->heat_penalty_remainder;
            uint32_t loss = total / 2U;
            g->heat_penalty_remainder = total % 2U;
            g->heat_work_ms = (g->heat_work_ms > loss) ? g->heat_work_ms - loss : 0U;
        }
    }

    if (g->heat_work_ms >= GAME_HEAT_GOAL_MS) {
        speed_score = 900U + ((GAME_HEAT_LIMIT_MS - g->stage_ms) * 100U / GAME_HEAT_LIMIT_MS);
        g->score = (speed_score > 1000U) ? 1000U : speed_score;
        return GAME_STEP_DONE;
    }
    if (g->stage_ms >= GAME_HEAT_LIMIT_MS) {
        g->step_failure = GAME_FAIL_HEAT_TIMEOUT;
        return GAME_STEP_FAILED;
    }
    if (g->stage_ms >= g->heat_move_ms) { schedule_heat_zone(g); }
    return GAME_STEP_RUNNING;
}

static void titrate_add_volume(Game *g, uint32_t delta_centi_ml)
{
    uint32_t before = g->titrate_volume_centi_ml;
    uint32_t after = limited_add(before, delta_centi_ml, UINT32_MAX);
    g->titrate_volume_centi_ml = after;
    g->titrate_ph100 = Game_TitratePh100(after, g->titrate_endpoint_centi_ml);
    g->indicator_color = Game_TitrateIndicatorForPh100(g->titrate_ph100);
    if (after > before) {
        uint32_t difference = (after > g->titrate_endpoint_centi_ml)
            ? (after - g->titrate_endpoint_centi_ml)
            : (g->titrate_endpoint_centi_ml - after);
        uint32_t distance_bp = (uint32_t)(((uint64_t)difference * 10000ULL)
            / g->titrate_endpoint_centi_ml);
        if (distance_bp <= 1000U) {
            uint32_t remaining = 1000U - distance_bp;
            g->titrate_flash_ms = 600U + ((remaining * 1800U) / 1000U);
        }
    }
}

static GameStepResult update_titrate(Game *g, const GameInput *in, uint32_t dt)
{
    g->vibration_level = (in->vibration_level > 4U) ? 4U : in->vibration_level;

    if (g->titrate_flash_ms > 0U) {
        uint32_t shake_factor = 1U + (uint32_t)g->vibration_level;
        uint64_t decay = (uint64_t)dt * (uint64_t)shake_factor;
        g->titrate_flash_ms = (decay >= (uint64_t)g->titrate_flash_ms)
            ? 0U : (g->titrate_flash_ms - (uint32_t)decay);
    }

    /* Count complete drip intervals while PB3 is held. The release sample
     * includes its final elapsed interval, then stops flow immediately.
     */
    if (button_event(in, GAME_BUTTON_ID_POUR, GAME_BUTTON_PRESS)) {
        g->titrate_pouring = true;
        g->titrate_drop_elapsed_ms = 0U;
    } else if (g->titrate_pouring && (dt > 0U)) {
        uint32_t elapsed = g->titrate_drop_elapsed_ms + dt;
        uint32_t drops = elapsed / GAME_TITRATE_DROP_PERIOD_MS;
        g->titrate_drop_elapsed_ms = elapsed % GAME_TITRATE_DROP_PERIOD_MS;
        if (drops > 0U) {
            titrate_add_volume(g, drops * GAME_TITRATE_DROP_CENTI_ML);
        }
    }
    if (button_event(in, GAME_BUTTON_ID_POUR, GAME_BUTTON_RELEASE)) {
        g->titrate_pouring = false;
        g->titrate_drop_elapsed_ms = 0U;
    }
    g->titrate_ph100 = Game_TitratePh100(g->titrate_volume_centi_ml,
                                         g->titrate_endpoint_centi_ml);
    g->indicator_color = Game_TitrateIndicatorForPh100(g->titrate_ph100);

    if (g->titrate_volume_centi_ml > g->titrate_endpoint_centi_ml) {
        uint32_t over = g->titrate_volume_centi_ml - g->titrate_endpoint_centi_ml;
        uint32_t drops = (over + GAME_TITRATE_DROP_CENTI_ML - 1U)
            / GAME_TITRATE_DROP_CENTI_ML;
        if (drops > TITRATE_MAX_OVER_DROPS) {
            g->step_failure = GAME_FAIL_TITRATE_OVER;
            return GAME_STEP_FAILED;
        }
    }
    if (button_event(in, GAME_BUTTON_ID_SKILL, GAME_BUTTON_PRESS)) {
        uint32_t over;
        uint32_t drops;
        uint32_t base_score;
        if (g->titrate_volume_centi_ml < g->titrate_endpoint_centi_ml) {
            g->step_failure = GAME_FAIL_TITRATE_EARLY;
            return GAME_STEP_FAILED;
        }
        over = g->titrate_volume_centi_ml - g->titrate_endpoint_centi_ml;
        drops = (over == 0U) ? 0U
            : (over + GAME_TITRATE_DROP_CENTI_ML - 1U)
                / GAME_TITRATE_DROP_CENTI_ML;
        if (drops > TITRATE_MAX_OVER_DROPS) {
            g->step_failure = GAME_FAIL_TITRATE_OVER;
            return GAME_STEP_FAILED;
        }
        base_score = (drops <= 1U) ? 1000U : 1000U - ((drops - 1U) * 120U);
        g->score = base_score;
        return GAME_STEP_DONE;
    }
    return GAME_STEP_RUNNING;
}

static GameStepResult update_current_step(Game *g, const GameInput *in, uint32_t dt)
{
    const GameStep *step = Game_GetCurrentStep(g);
    switch (step->type) {
    case GAME_STEP_POUR: return update_pour(g, in);
    case GAME_STEP_STIR: return update_stir(g, in, dt);
    case GAME_STEP_HEAT: return update_heat(g, in, dt);
    case GAME_STEP_TITRATE: return update_titrate(g, in, dt);
    default:
        g->step_failure = GAME_FAIL_AMOUNT;
        return GAME_STEP_FAILED;
    }
}

void Game_Init(Game *g, uint32_t seed, uint32_t now_ms)
{
    *g = (Game){0};
    g->state = GAME_WAIT_START;
    g->rng = (seed == 0U) ? 1U : seed;
    g->last_ms = now_ms;
}

void Game_Update(Game *g, const GameInput *in)
{
    uint32_t dt = in->now_ms - g->last_ms;
    GameStepResult result;
    g->last_ms = in->now_ms;
    if ((g->state == GAME_WAIT_START) || (g->state == GAME_RESULT)) {
        if (button_event(in, GAME_BUTTON_ID_START, GAME_BUTTON_PRESS)) {
            begin_round(g, in->now_ms);
        }
        return;
    }
    if (button_event(in, GAME_BUTTON_ID_CANCEL, GAME_BUTTON_PRESS)) {
        finish_round(g, GAME_FAIL_CANCEL);
        return;
    }

    result = update_current_step(g, in, dt);
    if (result == GAME_STEP_FAILED) {
        finish_round(g, g->step_failure);
    } else if (result == GAME_STEP_DONE) {
        complete_step(g, g->score);
    }
}

uint32_t Game_ProgressPercent(const Game *g)
{
    uint32_t result = 0U;
    if ((g->state == GAME_RESULT) && (g->failure == GAME_FAIL_NONE)) {
        result = 100U;
    } else if (g->state == GAME_STIR) {
        result = (g->stir_work_ms * 100U) / GAME_STIR_GOAL_MS;
        if ((result == 100U)
            && ((g->checks_done < g->step_check_count) || g->check_active)) { result = 99U; }
    } else if (g->state == GAME_HEAT) {
        result = (g->heat_work_ms * 100U) / GAME_HEAT_GOAL_MS;
    }
    return result;
}

uint16_t Game_TitratePh100(uint32_t volume_centi_ml, uint32_t endpoint_centi_ml)
{
    /* Dimensionless volume/end-point ratio in basis points. The fixed table
     * models a strong acid/strong base curve and resolves its steep region with
     * several close samples. Integer interpolation keeps it testable on-target.
     */
    static const uint16_t ratio_bp[20] = {
        0U, 1000U, 2500U, 5000U, 7500U, 9000U, 9500U, 9800U, 9900U, 9950U,
        10000U, 10050U, 10100U, 10200U, 10500U, 11000U, 12500U, 15000U, 20000U, 30000U
    };
    static const uint16_t ph100[20] = {
        100U, 105U, 112U, 130U, 160U, 200U, 230U, 280U, 310U, 340U,
        700U, 840U, 930U, 1030U, 1120U, 1180U, 1240U, 1270U, 1300U, 1320U
    };
    uint64_t ratio;
    uint32_t i;
    if (endpoint_centi_ml == 0U) { return ph100[19]; }
    if (volume_centi_ml <= endpoint_centi_ml) {
        ratio = ((uint64_t)volume_centi_ml * 10000ULL) / endpoint_centi_ml;
    } else {
        /* The pre-endpoint curve follows the randomized target; after it,
         * scale by absolute excess so one 0.20 mL drop stays light pink. */
        ratio = 10000ULL + (((uint64_t)(volume_centi_ml - endpoint_centi_ml) * 10000ULL)
            / TITRATE_PH_POST_ENDPOINT_REFERENCE_CENTI_ML);
    }
    if (ratio >= ratio_bp[19]) { return ph100[19]; }
    for (i = 1U; i < 20U; ++i) {
        if (ratio <= ratio_bp[i]) {
            uint32_t x0 = ratio_bp[i - 1U];
            uint32_t x1 = ratio_bp[i];
            uint32_t y0 = ph100[i - 1U];
            uint32_t y1 = ph100[i];
            uint32_t x = (uint32_t)ratio;
            uint32_t value = y0 + (((x - x0) * (y1 - y0)) / (x1 - x0));
            return (uint16_t)value;
        }
    }
    return ph100[19];
}

GameIndicatorColor Game_TitrateIndicatorForPh100(uint16_t ph100)
{
    if (ph100 < 820U) { return GAME_INDICATOR_CLEAR; }
    if (ph100 <= 1000U) { return GAME_INDICATOR_LIGHT_PINK; }
    return GAME_INDICATOR_DARK_PINK;
}

void Game_GetOutput(const Game *g, GameOutput *output)
{
    output->red = 0U;
    output->green = 0U;
    output->blue = 0U;
    /* The RGB module is an indicator for TITRATE only. Board LEDs report
     * playing, cue, success, and failure in every other state. */
    if (g->state == GAME_TITRATE) {
        uint32_t flash = (g->titrate_flash_ms * 1000U) / TITRATE_FLASH_MAX_MS;
        if (g->indicator_color == GAME_INDICATOR_LIGHT_PINK) {
            output->red = 180U; output->green = 20U; output->blue = 50U;
        } else if (g->indicator_color == GAME_INDICATOR_DARK_PINK) {
            output->red = 1000U; output->green = 40U; output->blue = 260U;
        }
        /* Shake shortens the transient pink flash. Permanent overshoot color
         * remains, so the LED also warns when more mixing cannot recover it.
         */
        if (output->red < flash) { output->red = (uint16_t)flash; }
        if (output->green < flash / 5U) { output->green = (uint16_t)(flash / 5U); }
        if (output->blue < flash / 3U) { output->blue = (uint16_t)(flash / 3U); }
    }
}

const char *Game_FailureText(GameFailure failure)
{
    switch (failure) {
    case GAME_FAIL_NONE: return "SUCCESS";
    case GAME_FAIL_AMOUNT: return "FAIL: ingredient error exceeds 50%";
    case GAME_FAIL_POUR_TIMEOUT: return "FAIL: pour time limit";
    case GAME_FAIL_STIR: return "FAIL: all skill checks missed";
    case GAME_FAIL_STIR_TIMEOUT: return "FAIL: stirring time limit";
    case GAME_FAIL_HEAT_TIMEOUT: return "FAIL: heating time limit";
    case GAME_FAIL_TITRATE_EARLY: return "FAIL: endpoint not reached";
    case GAME_FAIL_TITRATE_OVER: return "FAIL: titrant over endpoint";
    case GAME_FAIL_CANCEL: return "FAIL: round cancelled";
    default: return "Unknown result";
    }
}
