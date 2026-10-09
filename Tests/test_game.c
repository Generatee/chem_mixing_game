#include "game.h"
#include "game_view.h"
#include "board.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void sample(Game *g, uint32_t delta, GameButtonId button_id,
    GameButton button, uint16_t adc, bool valid, uint8_t vibration)
{
    GameInput in = { g->last_ms + delta, button, button_id, adc, valid, vibration };
    Game_Update(g, &in);
}

static void idle(Game *g, uint32_t delta, uint16_t adc, bool valid, uint8_t vibration)
{
    sample(g, delta, GAME_BUTTON_ID_NONE, GAME_BUTTON_NONE, adc, valid, vibration);
}

static void assert_rgb_off(const Game *g)
{
    GameOutput output;
    Game_GetOutput(g, &output);
    assert(output.red == 0U && output.green == 0U && output.blue == 0U);
}

static void start_as(Game *g, uint8_t recipe_index)
{
    uint32_t seed;
    for (seed = 1U; seed < 10000U; ++seed) {
        Game_Init(g, seed, 0U);
        sample(g, 10U, GAME_BUTTON_ID_START, GAME_BUTTON_PRESS, 0U, false, 0U);
        if (g->recipe_index == recipe_index) {
            assert(g->state == GAME_WAIT_RELEASE);
            sample(g, 10U, GAME_BUTTON_ID_START, GAME_BUTTON_RELEASE, 0U, false, 0U);
            assert(g->state == GAME_POUR_READY);
            return;
        }
    }
    assert(false && "could not seed all recipes");
}

static void pour_current(Game *g)
{
    const GameStep *step = Game_GetCurrentStep(g);
    uint32_t target;
    uint32_t flow;
    assert(step->type == GAME_STEP_POUR);
    if (g->state == GAME_WAIT_RELEASE) {
        sample(g, 10U, GAME_BUTTON_ID_START, GAME_BUTTON_RELEASE, 0U, false, 0U);
    }
    target = g->step_target_mg;
    flow = step->config.pour.flow_mg_per_ms;
    assert(flow > 0U);
    sample(g, 10U, GAME_BUTTON_ID_POUR, GAME_BUTTON_PRESS, 0U, false, 0U);
    sample(g, target / flow, GAME_BUTTON_ID_POUR, GAME_BUTTON_RELEASE, 0U, false, 0U);
    assert(g->state != GAME_RESULT || g->failure == GAME_FAIL_NONE);
}

static bool pointer_in(uint8_t pointer, uint8_t start, uint8_t width)
{
    return (pointer >= start) && ((uint32_t)pointer < ((uint32_t)start + width));
}

static void stir_current(Game *g, bool hit)
{
    uint32_t guard = 0U;
    const GameStep *step = Game_GetCurrentStep(g);
    assert(step->type == GAME_STEP_STIR);
    while ((g->state == GAME_STIR) && (guard < 12000U)) {
        GameButtonId id = GAME_BUTTON_ID_NONE;
        GameButton button = GAME_BUTTON_NONE;
        uint32_t age = g->stage_ms - g->check_start_ms;
        if (hit && g->check_active && (age >= GAME_SKILL_START_DELAY_MS)) {
            if (g->zone_count > 1U) {
                if (pointer_in(g->pointer, g->zone_start, g->zone_width)
                    && ((g->double_hit_mask & 1U) == 0U)) {
                    id = GAME_BUTTON_ID_SKILL; button = GAME_BUTTON_PRESS;
                } else if (pointer_in(g->pointer, g->zone2_start, g->zone2_width)
                    && ((g->double_hit_mask & 2U) == 0U)) {
                    id = GAME_BUTTON_ID_SKILL; button = GAME_BUTTON_PRESS;
                }
            } else if (pointer_in(g->pointer, g->zone_start, g->zone_width)) {
                id = GAME_BUTTON_ID_SKILL; button = GAME_BUTTON_PRESS;
            }
        }
        sample(g, 10U, id, button, 0U, false, 4U);
        ++guard;
    }
    assert(guard < 12000U);
}

static void stir_one_normal_check(Game *g, bool hit)
{
    uint8_t previous = g->checks_done;
    uint32_t guard = 0U;
    assert(g->state == GAME_STIR && g->zone_count == 1U);
    while ((g->checks_done == previous) && (guard < 1000U)) {
        GameButtonId id = GAME_BUTTON_ID_NONE;
        GameButton button = GAME_BUTTON_NONE;
        uint32_t age = g->stage_ms - g->check_start_ms;
        if (hit && g->check_active && (age >= GAME_SKILL_START_DELAY_MS)
            && pointer_in(g->pointer, g->zone_start, g->zone_width)) {
            id = GAME_BUTTON_ID_SKILL;
            button = GAME_BUTTON_PRESS;
        }
        sample(g, 10U, id, button, 0U, false, 0U);
        ++guard;
    }
    assert(guard < 1000U && g->checks_done == (uint8_t)(previous + 1U));
}

static void test_double_hit_feedback(Game *g)
{
    char frame[GAME_VIEW_CAPACITY];
    const char *zone;
    uint32_t guard = 0U;
    uint32_t i;
    assert(g->state == GAME_STIR && g->zone_count == 2U);
    while ((g->double_hit_mask == 0U) && (guard < 600U)) {
        bool press = g->check_active
            && ((g->stage_ms - g->check_start_ms) >= GAME_SKILL_START_DELAY_MS)
            && (g->pointer == (uint8_t)(g->zone_start + (g->zone_width / 2U)));
        sample(g, 10U, press ? GAME_BUTTON_ID_SKILL : GAME_BUTTON_ID_NONE,
            press ? GAME_BUTTON_PRESS : GAME_BUTTON_NONE, 0U, false, 4U);
        ++guard;
    }
    assert(guard < 600U && g->double_hit_mask == 1U);
    assert(g->check_active && g->checks_done == 0U);
    assert(GameView_FormatLive(g, frame, sizeof(frame)) > 0U);
    zone = strstr(frame, "ZONE    [\033[1;33m");
    assert(zone != NULL);
    zone += strlen("ZONE    [\033[1;33m");
    for (i = g->zone_start; i < (uint32_t)g->zone_start + g->zone_width; ++i) {
        assert(zone[i] == '_');
    }
    for (i = g->zone2_start; i < (uint32_t)g->zone2_start + g->zone2_width; ++i) {
        assert(zone[i] == '#' || zone[i] == 'x');
    }
}

static void heat_current(Game *g, bool follow)
{
    uint32_t guard = 0U;
    assert(Game_GetCurrentStep(g)->type == GAME_STEP_HEAT);
    while ((g->state == GAME_HEAT) && (guard < 10000U)) {
        uint16_t adc = 0U;
        if (follow) {
            uint32_t center = (uint32_t)g->zone_start + 4U;
            uint32_t raw = (center * 4095U) / (GAME_BAR_WIDTH - 1U);
            adc = (uint16_t)(4095U - raw);
        }
        idle(g, 10U, adc, follow, 0U);
        ++guard;
    }
    assert(guard < 10000U);
}

static void heat_fast_with_reaction_delay(Game *g)
{
    uint8_t history[20];
    uint32_t i;
    uint32_t guard = 0U;
    uint8_t next = 0U;
    assert(Game_GetCurrentStep(g)->type == GAME_STEP_HEAT);
    assert(Game_GetCurrentStep(g)->config.heat.pattern == GAME_HEAT_FAST);
    for (i = 0U; i < 20U; ++i) { history[i] = g->zone_start; }
    while ((g->state == GAME_HEAT) && (guard < 4500U)) {
        uint32_t center = (uint32_t)history[next] + (g->zone_width / 2U);
        uint32_t raw = (center * 4095U) / (GAME_BAR_WIDTH - 1U);
        history[next] = g->zone_start;
        next = (uint8_t)((next + 1U) % 20U);
        idle(g, 10U, (uint16_t)(4095U - raw), true, 0U);
        ++guard;
    }
    assert(g->state != GAME_RESULT || g->failure == GAME_FAIL_NONE);
    assert(g->state != GAME_HEAT); /* A 200 ms human response can still finish FAST. */
}

static void titrate_pour(Game *g, uint32_t drops)
{
    assert(drops > 0U);
    sample(g, 10U, GAME_BUTTON_ID_POUR, GAME_BUTTON_PRESS, 4095U, true, 0U);
    idle(g, drops * GAME_TITRATE_DROP_PERIOD_MS - 10U, 4095U, true, 0U);
    sample(g, 10U, GAME_BUTTON_ID_POUR, GAME_BUTTON_RELEASE, 4095U, true, 0U);
}

static void titrate_to_endpoint(Game *g)
{
    uint32_t remaining = g->titrate_endpoint_centi_ml - g->titrate_volume_centi_ml;
    assert(g->titrate_endpoint_centi_ml >= 600U
        && g->titrate_endpoint_centi_ml <= 1000U);
    assert((remaining % GAME_TITRATE_DROP_CENTI_ML) == 0U);
    titrate_pour(g, remaining / GAME_TITRATE_DROP_CENTI_ML);
    assert(g->titrate_volume_centi_ml == g->titrate_endpoint_centi_ml);
}

static void titrate_confirm(Game *g)
{
    sample(g, 10U, GAME_BUTTON_ID_SKILL, GAME_BUTTON_PRESS, 4095U, true, 0U);
}

static void play_to_end(Game *g)
{
    uint32_t guard = 0U;
    while ((g->state != GAME_RESULT) && (guard < 10U)) {
        const GameStep *step = Game_GetCurrentStep(g);
        if (step->type == GAME_STEP_POUR) { pour_current(g); }
        else if (step->type == GAME_STEP_STIR) { stir_current(g, true); }
        else if (step->type == GAME_STEP_HEAT) { heat_current(g, true); }
        else if (step->type == GAME_STEP_TITRATE) {
            titrate_to_endpoint(g);
            titrate_confirm(g);
        }
        ++guard;
    }
    assert(guard < 10U);
    assert(g->state == GAME_RESULT);
}

static void test_recipe_tables_and_full_runs(void)
{
    static const char *const names[4] = { "Azure", "Amber", "Jade", "Violet" };
    uint8_t recipe_id;
    for (recipe_id = 0U; recipe_id < 4U; ++recipe_id) {
        Game g;
        char frame[GAME_VIEW_CAPACITY];
        const GameRecipe *recipe;
        start_as(&g, recipe_id);
        recipe = Game_GetRecipe(&g);
        assert(strcmp(recipe->name, names[recipe_id]) == 0);
        assert(recipe->step_count <= GAME_MAX_STEPS);
        assert(GameView_Format(&g, frame, sizeof(frame)) > 0U);
        assert(strstr(frame, recipe->product_name) != NULL);
        assert(strstr(frame, recipe->ingredient_names[0]) != NULL);
        if (recipe->ingredient_names[1] != NULL) {
            assert(strstr(frame, recipe->ingredient_names[1]) != NULL);
        } else {
            assert(recipe->titrant_name != NULL);
            assert(strstr(frame, recipe->titrant_name) != NULL);
        }
        assert_rgb_off(&g);
        play_to_end(&g);
        assert(g.failure == GAME_FAIL_NONE);
        assert(g.score <= 1000U && g.stats.rounds == 1U && g.stats.successes == 1U);
        assert_rgb_off(&g);
        {
            uint32_t i;
            uint32_t sum = 0U;
            for (i = 0U; i < Game_GetRecipe(&g)->step_count; ++i) {
                assert(g.step_scores[i] <= 1000U);
                sum += g.step_scores[i];
            }
            assert(g.score == sum / Game_GetRecipe(&g)->step_count);
        }
    }

    {
        Game g;
        const GameRecipe *recipe;
        start_as(&g, 0U);
        recipe = Game_GetRecipe(&g);
        assert(recipe->steps[0].type == GAME_STEP_POUR);
        assert(recipe->steps[1].type == GAME_STEP_POUR);
        assert(recipe->steps[0].config.pour.ingredient != recipe->steps[1].config.pour.ingredient);
        assert(recipe->steps[0].config.pour.flow_mg_per_ms != 0U);
        assert(recipe->steps[1].config.pour.target_mg != recipe->steps[0].config.pour.target_mg);
    }
}

static void test_titration_cases(void)
{
    Game g;
    GameOutput output;

    start_as(&g, 2U);
    pour_current(&g);
    assert(g.state == GAME_TITRATE);
    assert(g.titrate_endpoint_centi_ml >= 600U && g.titrate_endpoint_centi_ml <= 1000U);
    assert((g.titrate_endpoint_centi_ml % GAME_TITRATE_DROP_CENTI_ML) == 0U);
    assert((g.titrate_endpoint_centi_ml / GAME_TITRATE_DROP_CENTI_ML)
        * GAME_TITRATE_DROP_PERIOD_MS <= 5000U);
    assert((g.titrate_endpoint_centi_ml / GAME_TITRATE_DROP_CENTI_ML)
        * GAME_TITRATE_DROP_PERIOD_MS >= 3000U);
    sample(&g, 10U, GAME_BUTTON_ID_SKILL, GAME_BUTTON_PRESS, 100U, true, 0U);
    assert(g.state == GAME_RESULT && g.failure == GAME_FAIL_TITRATE_EARLY && g.score == 0U);
    assert_rgb_off(&g);

    start_as(&g, 2U);
    pour_current(&g);
    assert(g.state == GAME_TITRATE);
    idle(&g, 10U, 4095U, true, 0U);
    idle(&g, 500U, 4095U, true, 0U);
    assert(g.titrate_volume_centi_ml == 0U); /* Pot position cannot dispense. */
    sample(&g, 10U, GAME_BUTTON_ID_POUR, GAME_BUTTON_PRESS, 4095U, true, 0U);
    sample(&g, GAME_TITRATE_DROP_PERIOD_MS - 10U, GAME_BUTTON_ID_POUR,
        GAME_BUTTON_RELEASE, 4095U, true, 0U);
    assert(g.titrate_volume_centi_ml == 0U); /* A short press is not a whole drop. */
    sample(&g, 10U, GAME_BUTTON_ID_POUR, GAME_BUTTON_PRESS, 4095U, true, 0U);
    idle(&g, GAME_TITRATE_DROP_PERIOD_MS - 10U, 4095U, true, 0U);
    assert(g.titrate_volume_centi_ml == 0U);
    idle(&g, 10U, 4095U, true, 0U);
    assert(g.titrate_volume_centi_ml == GAME_TITRATE_DROP_CENTI_ML);
    sample(&g, 10U, GAME_BUTTON_ID_POUR, GAME_BUTTON_RELEASE, 4095U, true, 0U);
    assert(g.titrate_volume_centi_ml == GAME_TITRATE_DROP_CENTI_ML);
    idle(&g, 500U, 4095U, true, 0U);
    assert(g.titrate_volume_centi_ml == GAME_TITRATE_DROP_CENTI_ML);
    titrate_to_endpoint(&g);
    Game_GetOutput(&g, &output);
    assert(output.red > 900U && output.green > 0U && output.blue > 0U);
    {
        uint32_t flash_before_shake = g.titrate_flash_ms;
        uint16_t red_before_shake = output.red;
        idle(&g, 100U, 4095U, true, 4U);
        Game_GetOutput(&g, &output);
        assert(g.titrate_flash_ms + 400U <= flash_before_shake);
        assert(output.red < red_before_shake);
    }
    titrate_confirm(&g);
    assert(g.state == GAME_STIR && g.failure == GAME_FAIL_NONE);
    assert_rgb_off(&g);

    /* Finish the rest of Jade after an exact endpoint. */
    stir_current(&g, true);
    assert(g.state == GAME_RESULT && g.failure == GAME_FAIL_NONE);

    start_as(&g, 2U);
    pour_current(&g);
    titrate_to_endpoint(&g);
    titrate_pour(&g, 1U);
    assert(g.titrate_volume_centi_ml == g.titrate_endpoint_centi_ml
        + GAME_TITRATE_DROP_CENTI_ML);
    Game_GetOutput(&g, &output);
    {
        uint16_t red_before_shake = output.red;
        idle(&g, 500U, 4095U, true, 4U);
        Game_GetOutput(&g, &output);
        assert(output.red < red_before_shake);
        assert(output.red > 0U); /* One drop over leaves only faint persistent pink. */
    }
    titrate_confirm(&g);
    assert(g.state == GAME_STIR && g.step_scores[1] == 1000U);

    start_as(&g, 2U);
    pour_current(&g);
    titrate_to_endpoint(&g);
    {
        uint8_t drop;
        for (drop = 0U; drop < 6U; ++drop) { titrate_pour(&g, 1U); }
    }
    assert(g.state == GAME_RESULT && g.failure == GAME_FAIL_TITRATE_OVER && g.score == 0U);

    start_as(&g, 2U);
    pour_current(&g);
    idle(&g, 120000U, 4095U, true, 0U);
    assert(g.state == GAME_TITRATE && g.titrate_volume_centi_ml == 0U);
    titrate_to_endpoint(&g);
    idle(&g, 120000U, 4095U, true, 4U);
    assert(g.state == GAME_TITRATE);
    titrate_confirm(&g);
    assert(g.state == GAME_STIR && g.step_scores[1] == 1000U);
}

static void test_stir_and_heat_variants(void)
{
    Game g;
    uint8_t recipe_id;
    bool reverse_checked = false;
    for (recipe_id = 0U; recipe_id < 4U; ++recipe_id) {
        start_as(&g, recipe_id);
        while ((g.state != GAME_RESULT) && (g.step_index < Game_GetRecipe(&g)->step_count)) {
            const GameStep *step = Game_GetCurrentStep(&g);
            if (step->type == GAME_STEP_POUR) { pour_current(&g); }
            else if (step->type == GAME_STEP_TITRATE) {
                titrate_to_endpoint(&g);
                titrate_confirm(&g);
            } else if (step->type == GAME_STEP_STIR) {
                GameStirPattern pattern = step->config.stir.pattern;
                if (pattern == GAME_STIR_REVERSE) {
                    assert((uint32_t)g.zone_start + g.zone_width <= GAME_BAR_WIDTH - 13U);
                } else {
                    assert(g.zone_start >= 13U);
                }
                if (pattern == GAME_STIR_DOUBLE) {
                    assert(((uint32_t)g.zone_start + g.zone_width <= g.zone2_start)
                        || ((uint32_t)g.zone2_start + g.zone2_width <= g.zone_start));
                    assert(g.zone2_start >= 13U);
                    test_double_hit_feedback(&g);
                }
                if (recipe_id == 2U) {
                    uint32_t guard = 0U;
                    assert(pattern == GAME_STIR_NORMAL);
                    while (!g.check_active && guard < 300U) {
                        idle(&g, 10U, 0U, false, 0U);
                        ++guard;
                    }
                    assert(g.check_active && g.cue_active);
                }
                if ((pattern == GAME_STIR_REVERSE) && !reverse_checked) {
                    uint32_t guard = 0U;
                    while (!g.check_active && (guard < 300U)) {
                        idle(&g, 10U, 0U, false, 0U);
                        ++guard;
                    }
                    while (g.check_active
                        && ((g.stage_ms - g.check_start_ms) < GAME_SKILL_START_DELAY_MS)
                        && (guard < 500U)) {
                        idle(&g, 10U, 0U, false, 0U);
                        ++guard;
                    }
                    assert(guard < 500U && g.pointer == (GAME_BAR_WIDTH - 1U));
                    {
                        uint8_t start_pointer = g.pointer;
                        while ((g.pointer == start_pointer) && (guard < 520U)) {
                            idle(&g, 10U, 0U, false, 0U);
                            ++guard;
                        }
                        assert(g.pointer < start_pointer);
                    }
                    reverse_checked = true;
                }
                stir_current(&g, true);
            } else if (step->type == GAME_STEP_HEAT) {
                heat_current(&g, true);
            }
        }
        assert(g.state == GAME_RESULT && g.failure == GAME_FAIL_NONE);
    }

    {
        uint32_t seed;
        uint32_t checked = 0U;
        for (seed = 1U; (seed < 1000U) && (checked < 16U); ++seed) {
            Game_Init(&g, seed, 0U);
            sample(&g, 10U, GAME_BUTTON_ID_START, GAME_BUTTON_PRESS, 0U, false, 0U);
            if (g.recipe_index != 3U) { continue; }
            sample(&g, 10U, GAME_BUTTON_ID_START, GAME_BUTTON_RELEASE, 0U, false, 0U);
            pour_current(&g);
            titrate_to_endpoint(&g);
            titrate_confirm(&g);
            assert(g.state == GAME_HEAT && g.zone_width == 11U);
            assert(g.heat_move_ms >= 1100U && g.heat_move_ms <= 1600U);
            heat_fast_with_reaction_delay(&g);
            assert(g.state == GAME_STIR);
            ++checked;
        }
        assert(checked == 16U);
    }
}

static void test_heat_dart_progress_rate(void)
{
    Game g;
    uint32_t center;
    uint32_t raw;
    uint32_t before;
    uint32_t guard = 0U;
    uint32_t i;
    uint16_t adc;
    start_as(&g, 1U);
    pour_current(&g);
    stir_current(&g, true);
    pour_current(&g);
    assert(g.state == GAME_HEAT);
    assert(Game_GetCurrentStep(&g)->config.heat.pattern == GAME_HEAT_DART);
    center = (uint32_t)g.zone_start + (g.zone_width / 2U);
    raw = (center * 4095U) / (GAME_BAR_WIDTH - 1U);
    adc = (uint16_t)(4095U - raw);
    while (!pointer_in(g.pointer, (uint8_t)(g.zone_start + 1U),
        (uint8_t)(g.zone_width - 2U)) && guard < 100U) {
        idle(&g, 10U, adc, true, 0U);
        ++guard;
    }
    assert(guard < 100U && g.heat_move_ms > g.stage_ms + 200U);
    before = g.heat_work_ms;
    for (i = 0U; i < 10U; ++i) { idle(&g, 10U, adc, true, 0U); }
    assert(g.heat_work_ms - before == 175U);
    before = g.heat_work_ms;
    idle(&g, 100U, adc, true, 0U);
    assert(g.heat_work_ms - before == 175U);
}

static void test_stir_checks_continue_until_progress_finishes(void)
{
    Game g;
    char frame[GAME_VIEW_CAPACITY];
    uint8_t i;
    start_as(&g, 0U);
    pour_current(&g);
    pour_current(&g);
    assert(g.state == GAME_STIR && g.step_check_count == 3U);
    for (i = 0U; i < 3U; ++i) { stir_one_normal_check(&g, true); }
    assert(g.state == GAME_STIR && g.checks_done == 3U);
    assert(g.stir_work_ms < GAME_STIR_GOAL_MS);
    stir_one_normal_check(&g, false);
    assert(g.checks_done == 4U && g.state == GAME_STIR);
    assert(GameView_FormatLive(&g, frame, sizeof(frame)) <= 483U);
    assert(strstr(frame, "Checks 4 (min 3)") != NULL);
    stir_current(&g, true);
    assert(g.state == GAME_HEAT && g.step_scores[2] < 1000U);
}

static void test_skill_zone_stays_away_from_pointer_spawn(void)
{
    Game g;
    uint8_t i;
    start_as(&g, 0U);
    pour_current(&g);
    pour_current(&g);
    for (i = 0U; i < 8U; ++i) {
        assert(g.zone_start >= 13U);
        stir_one_normal_check(&g, true);
        assert(g.state == GAME_STIR);
    }

    start_as(&g, 1U);
    pour_current(&g);
    for (i = 0U; i < 8U; ++i) {
        assert((uint32_t)g.zone_start + g.zone_width <= GAME_BAR_WIDTH - 13U);
        stir_one_normal_check(&g, true);
        assert(g.state == GAME_STIR);
    }
}

static void test_cancel_every_recipe_step(void)
{
    uint8_t recipe_id;
    for (recipe_id = 0U; recipe_id < 4U; ++recipe_id) {
        uint8_t target_step;
        uint8_t step_count;
        Game probe;
        start_as(&probe, recipe_id);
        step_count = Game_GetRecipe(&probe)->step_count;
        for (target_step = 0U; target_step < step_count; ++target_step) {
            Game g;
            uint8_t completed;
            start_as(&g, recipe_id);
            for (completed = 0U; completed < target_step; ++completed) {
                const GameStep *step = Game_GetCurrentStep(&g);
                if (step->type == GAME_STEP_POUR) { pour_current(&g); }
                else if (step->type == GAME_STEP_STIR) { stir_current(&g, true); }
                else if (step->type == GAME_STEP_HEAT) { heat_current(&g, true); }
                else if (step->type == GAME_STEP_TITRATE) {
                    titrate_to_endpoint(&g);
                    titrate_confirm(&g);
                }
                assert(g.state != GAME_RESULT || g.failure == GAME_FAIL_NONE);
            }
            assert(g.step_index == target_step);
            sample(&g, 10U, GAME_BUTTON_ID_CANCEL, GAME_BUTTON_PRESS, 100U, true, 0U);
            assert(g.state == GAME_RESULT && g.failure == GAME_FAIL_CANCEL && g.score == 0U);
        }
    }
}

static void test_pure_ph_model_and_rendering(void)
{
    Game g;
    GameOutput output;
    char buffer[GAME_VIEW_CAPACITY];
    uint32_t volume;
    uint32_t endpoint;
    uint16_t previous = 0U;
    size_t live_size;
    start_as(&g, 2U);
    pour_current(&g);
    assert(g.state == GAME_TITRATE);
    for (volume = 0U; volume <= 7000U; ++volume) {
        uint16_t current = Game_TitratePh100(volume, 2000U);
        assert(current >= previous);
        previous = current;
    }
    for (endpoint = 600U; endpoint <= 1000U; endpoint += 400U) {
        previous = 0U;
        for (volume = 0U; volume <= endpoint + 120U; volume += 20U) {
            uint16_t current = Game_TitratePh100(volume, endpoint);
            assert(current >= previous);
            previous = current;
        }
    }
    assert(Game_TitratePh100(0U, 2000U) == 100U);
    assert(Game_TitratePh100(1990U, 2000U) < Game_TitratePh100(2000U, 2000U));
    assert(Game_TitratePh100(2000U, 2000U) < Game_TitratePh100(2010U, 2000U));
    assert(Game_TitrateIndicatorForPh100(Game_TitratePh100(620U, 600U))
        == GAME_INDICATOR_LIGHT_PINK);
    assert(Game_TitrateIndicatorForPh100(Game_TitratePh100(640U, 600U))
        == GAME_INDICATOR_DARK_PINK);
    assert(Game_TitrateIndicatorForPh100(819U) == GAME_INDICATOR_CLEAR);
    assert(Game_TitrateIndicatorForPh100(820U) == GAME_INDICATOR_LIGHT_PINK);
    assert(Game_TitrateIndicatorForPh100(1000U) == GAME_INDICATOR_LIGHT_PINK);
    assert(Game_TitrateIndicatorForPh100(1001U) == GAME_INDICATOR_DARK_PINK);
    assert(GameView_Format(&g, buffer, sizeof(buffer)) > 0U);
    assert(strstr(buffer, "RECIPE STEPS") != NULL);
    assert(strstr(buffer, "TITRATE") != NULL);
    assert(strstr(buffer, "hold POUR") != NULL);
    assert(strstr(buffer, "PROGRESS") == NULL);
    assert(strstr(buffer, "BURETTE") == NULL);
    assert(strstr(buffer, "48;2;") == NULL);
    live_size = GameView_FormatLive(&g, buffer, sizeof(buffer));
    assert(live_size > 0U && live_size <= 483U);
    assert(strstr(buffer, "PROGRESS") == NULL);
    Game_GetOutput(&g, &output);
    assert(output.red <= 1000U && output.green <= 1000U && output.blue <= 1000U);
}

static void test_failures_cancel_stats_and_uart_budget(void)
{
    Game g;
    char frame[GAME_VIEW_CAPACITY];
    size_t live_size;
    start_as(&g, 0U);
    sample(&g, 10U, GAME_BUTTON_ID_CANCEL, GAME_BUTTON_PRESS, 0U, false, 0U);
    assert(g.state == GAME_RESULT && g.failure == GAME_FAIL_CANCEL && g.score == 0U);
    assert(g.stats.rounds == 1U && g.stats.successes == 0U);
    assert_rgb_off(&g);
    assert(GameView_Format(&g, frame, sizeof(frame)) > 0U);

    start_as(&g, 0U);
    {
        const GameStep *pour = Game_GetCurrentStep(&g);
        sample(&g, 10U, GAME_BUTTON_ID_POUR, GAME_BUTTON_PRESS, 0U, false, 0U);
        assert(g.state == GAME_POURING);
        assert_rgb_off(&g);
        live_size = GameView_FormatLive(&g, frame, sizeof(frame));
        assert(live_size > 0U && live_size <= 483U);
        sample(&g, g.step_target_mg / pour->config.pour.flow_mg_per_ms,
            GAME_BUTTON_ID_POUR, GAME_BUTTON_RELEASE, 0U, false, 0U);
    }
    while (g.state == GAME_POUR_READY) {
        const GameStep *step = Game_GetCurrentStep(&g);
        if (step->type == GAME_STEP_POUR) { pour_current(&g); }
        else { break; }
    }
    assert(g.state == GAME_STIR);
    assert_rgb_off(&g);
    live_size = GameView_FormatLive(&g, frame, sizeof(frame));
    assert(live_size > 0U && live_size <= 483U);
    stir_current(&g, true);
    assert(g.state == GAME_HEAT);
    assert_rgb_off(&g);
    live_size = GameView_FormatLive(&g, frame, sizeof(frame));
    assert(live_size > 0U && live_size <= 483U);
    assert(strstr(frame, "(min 3)") != NULL);
    heat_current(&g, true);
    assert(g.state == GAME_RESULT && g.stats.high_score == g.score);
    assert(g.stats.rounds == 1U && g.stats.successes == 1U);
    assert(!Board_Init());
}

static void test_previous_regressions(void)
{
    Game g;
    Game_Init(&g, 123U, UINT32_MAX - 40U);
    assert_rgb_off(&g);
    sample(&g, 10U, GAME_BUTTON_ID_START, GAME_BUTTON_PRESS, 0U, false, 0U);
    sample(&g, 10U, GAME_BUTTON_ID_START, GAME_BUTTON_RELEASE, 0U, false, 0U);
    {
        const GameStep *pour = Game_GetCurrentStep(&g);
        uint32_t held = g.step_target_mg / pour->config.pour.flow_mg_per_ms;
        sample(&g, 10U, GAME_BUTTON_ID_POUR, GAME_BUTTON_PRESS, 0U, false, 0U);
        sample(&g, held, GAME_BUTTON_ID_POUR, GAME_BUTTON_RELEASE, 0U, false, 0U);
        assert(g.failure == GAME_FAIL_NONE);
        assert((g.poured_mg[0] + g.poured_mg[1]) > 0U);
    }

    start_as(&g, 0U);
    sample(&g, 10U, GAME_BUTTON_ID_POUR, GAME_BUTTON_PRESS, 0U, false, 0U);
    idle(&g, GAME_POUR_LIMIT_MS, 0U, false, 0U);
    assert(g.state == GAME_RESULT && g.failure == GAME_FAIL_POUR_TIMEOUT);

    start_as(&g, 0U);
    sample(&g, 10U, GAME_BUTTON_ID_POUR, GAME_BUTTON_PRESS, 0U, false, 0U);
    sample(&g, 200U, GAME_BUTTON_ID_POUR, GAME_BUTTON_RELEASE, 0U, false, 0U);
    assert(g.state == GAME_RESULT && g.failure == GAME_FAIL_AMOUNT);

    start_as(&g, 0U);
    pour_current(&g);
    pour_current(&g);
    assert(g.state == GAME_STIR);
    while (!g.check_active) { idle(&g, 10U, 0U, false, 0U); }
    sample(&g, 10U, GAME_BUTTON_ID_SKILL, GAME_BUTTON_PRESS, 0U, false, 0U);
    assert(g.checks_done == 0U && g.hits == 0U); /* Warning-delay press is ignored. */
    sample(&g, 10U, GAME_BUTTON_ID_CANCEL, GAME_BUTTON_PRESS, 0U, false, 0U);
    assert(g.failure == GAME_FAIL_CANCEL);

    start_as(&g, 0U);
    pour_current(&g);
    pour_current(&g);
    stir_current(&g, false);
    assert(g.state == GAME_RESULT && g.failure == GAME_FAIL_STIR);

    start_as(&g, 0U);
    pour_current(&g);
    pour_current(&g);
    stir_current(&g, true);
    assert(g.state == GAME_HEAT);
    idle(&g, 2000U, 0U, false, 0U);
    assert_rgb_off(&g);
    heat_current(&g, false);
    assert(g.state == GAME_RESULT && g.failure == GAME_FAIL_HEAT_TIMEOUT);

    start_as(&g, 0U);
    play_to_end(&g);
    {
        uint32_t best = g.stats.high_score;
        sample(&g, 10U, GAME_BUTTON_ID_START, GAME_BUTTON_PRESS, 0U, false, 0U);
        assert(g.state == GAME_WAIT_RELEASE && g.stats.high_score == best);
        assert(g.poured_mg[0] == 0U && g.score == 0U);
        sample(&g, 10U, GAME_BUTTON_ID_CANCEL, GAME_BUTTON_PRESS, 0U, false, 0U);
        assert(g.stats.rounds == 2U && g.stats.high_score == best);
    }
}

int main(int argc, char **argv)
{
    Game g;
    if ((argc > 1) && (strcmp(argv[1], "--demo") == 0)) {
        start_as(&g, 0U);
        play_to_end(&g);
        {
            char frame[GAME_VIEW_CAPACITY];
            size_t size = GameView_Format(&g, frame, sizeof(frame));
            assert(size > 0U);
            (void)fwrite(frame, 1U, size, stdout);
        }
        return 0;
    }
    Game_Init(&g, 0U, UINT32_MAX - 20U);
    assert(g.state == GAME_WAIT_START);
    test_recipe_tables_and_full_runs();
    test_titration_cases();
    test_stir_and_heat_variants();
    test_heat_dart_progress_rate();
    test_stir_checks_continue_until_progress_finishes();
    test_skill_zone_stays_away_from_pointer_spawn();
    test_cancel_every_recipe_step();
    test_pure_ph_model_and_rendering();
    test_failures_cancel_stats_and_uart_budget();
    test_previous_regressions();
    puts("PASS: data-driven recipes, step-average scoring, stir/heat variants,");
    puts("titration timed hold/endpoints/RGB fade model, monotonic pH, ANSI UI, UART budget.");
    return 0;
}
