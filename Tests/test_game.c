#include "game.h"
#include "game_view.h"
#include "board.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void step_with_vibration(Game *g, uint32_t delta,
    GameButtonId button_id, GameButton button, uint16_t adc, bool valid,
    uint8_t vibration_level)
{
    GameInput in = { g->last_ms + delta, button, button_id, adc, valid,
        vibration_level };
    Game_Update(g, &in);
}
static void step(Game *g, uint32_t delta, GameButtonId button_id,
    GameButton button, uint16_t adc, bool valid)
{
    step_with_vibration(g, delta, button_id, button, adc, valid, 0U);
}
static void idle(Game *g, uint32_t delta, uint16_t adc, bool valid)
{
    step(g, delta, GAME_BUTTON_ID_NONE, GAME_BUTTON_NONE, adc, valid);
}
static void start(Game *g)
{
    step(g, 10U, GAME_BUTTON_ID_START, GAME_BUTTON_PRESS, 0U, false);
    assert(g->state == GAME_WAIT_RELEASE);
    idle(g, 100U, 0U, false);
    assert(g->state == GAME_WAIT_RELEASE);
    step(g, 10U, GAME_BUTTON_ID_START, GAME_BUTTON_RELEASE, 0U, false);
    assert(g->state == GAME_POUR_READY);
}
static void pour_exact(Game *g)
{
    uint32_t i;
    for (i = 0U; i < 2U; ++i) {
        uint32_t held = Game_GetRecipe(g)->target_mg[i] / 10U;
        step(g, 10U, GAME_BUTTON_ID_POUR, GAME_BUTTON_PRESS, 0U, false);
        step(g, held, GAME_BUTTON_ID_POUR, GAME_BUTTON_RELEASE, 0U, false);
    }
    assert(g->state == GAME_STIR);
}
static void stir(Game *g, bool hit)
{
    uint32_t guard = 0U;
    while ((g->state == GAME_STIR) && (guard < 5000U)) {
        GameButton button = GAME_BUTTON_NONE;
        if (hit && g->check_active && (g->stage_ms - g->check_start_ms
                >= GAME_SKILL_START_DELAY_MS)
            && (g->pointer == (uint8_t)(g->zone_start + 4U))) {
            button = GAME_BUTTON_PRESS;
        }
        step_with_vibration(g, 10U,
            (button == GAME_BUTTON_PRESS) ? GAME_BUTTON_ID_SKILL
                : GAME_BUTTON_ID_NONE,
            button, 0U, false, 1U);
        ++guard;
    }
    assert(guard < 5000U);
    assert(g->checks_done == GAME_SKILL_COUNT);
}
static void heat(Game *g, bool hit)
{
    uint32_t guard = 0U;
    while ((g->state == GAME_HEAT) && (guard < 5000U)) {
        uint16_t adc = (uint16_t)((59U - ((uint32_t)g->zone_start + 4U))
            * 4095U / 59U);
        idle(g, 10U, adc, hit);
        ++guard;
    }
    assert(guard < 5000U);
    assert(g->state == GAME_RESULT);
}
static void snapshot(const Game *g)
{
    char frame[GAME_VIEW_CAPACITY];
    assert(GameView_Format(g, frame, sizeof(frame)) > 0U);
    puts(frame + 11); /* Remove ESC[0m ESC[2J ESC[H for a readable transcript. */
}
int main(int argc, char **argv)
{
    Game g;
    Game cancel_game;
    uint32_t saved_score;
    uint32_t guard;
    uint8_t zone_before;
    uint8_t zone_target;
    uint32_t zone_wait;
    uint32_t zone_delta;
    char tiny[2];
    char frame[GAME_VIEW_CAPACITY];
    bool demo = (argc > 1) && (strcmp(argv[1], "--demo") == 0);
    Game_Init(&g, 123U, 0U);
    assert(g.stats.rounds == 0U);
    assert(!Board_Init()); /* Scaffold must not claim hardware readiness. */
    assert(GameView_Format(&g, tiny, sizeof(tiny)) == 0U);
    start(&g);
    if (demo) { snapshot(&g); }
    pour_exact(&g);
    if (demo) { snapshot(&g); }
    stir(&g, true);
    assert(g.state == GAME_HEAT && g.hits == 3U && g.perfects == 3U);
    if (demo) { snapshot(&g); }
    heat(&g, true);
    assert(g.failure == GAME_FAIL_NONE && g.score <= 1000U && g.score > 900U);
    assert(g.stats.rounds == 1U && g.stats.successes == 1U);
    saved_score = g.score;
    if (demo) { snapshot(&g); }
    start(&g);
    assert(g.stats.high_score == saved_score && g.score == 0U && g.poured_mg[0] == 0U);
    step(&g, 10U, GAME_BUTTON_ID_POUR, GAME_BUTTON_PRESS, 0U, false);
    step(&g, 200U, GAME_BUTTON_ID_POUR, GAME_BUTTON_RELEASE, 0U, false);
    assert(g.state == GAME_RESULT && g.failure == GAME_FAIL_AMOUNT && g.score == 0U);
    assert(g.stats.rounds == 2U && g.stats.high_score == saved_score);
    if (demo) { snapshot(&g); }
    start(&g);
    step(&g, 10U, GAME_BUTTON_ID_POUR, GAME_BUTTON_PRESS, 0U, false);
    idle(&g, GAME_POUR_LIMIT_MS, 0U, false);
    assert(g.failure == GAME_FAIL_POUR_TIMEOUT);
    start(&g); pour_exact(&g); stir(&g, false);
    assert(g.state == GAME_RESULT && g.failure == GAME_FAIL_STIR);
    start(&g); pour_exact(&g); stir(&g, true); heat(&g, false);
    assert(g.failure == GAME_FAIL_HEAT_TIMEOUT && g.score == 0U);
    assert(g.stats.rounds == 5U && g.stats.successes == 1U);
    idle(&g, 100U, 0U, false);
    assert(g.stats.rounds == 5U); /* Result isn't counted every loop. */
    Game_Init(&g, 0U, UINT32_MAX - 50U);
    start(&g); pour_exact(&g); /* Tick rollover must preserve poured amounts. */
    assert(g.stats.high_score == 0U && g.stats.rounds == 0U);
    /* Early press during warning cannot earn a hit. */
    while (!g.check_active) { idle(&g, 10U, 0U, false); }
    step(&g, 10U, GAME_BUTTON_ID_POUR, GAME_BUTTON_PRESS, 0U, false);
    assert(g.hits == 0U && g.checks_done == 0U);
    /* Width bounds and smooth ADC tracking at both extremes. */
    stir(&g, true);
    zone_before = g.zone_start;
    zone_wait = g.heat_move_ms - g.stage_ms;
    idle(&g, zone_wait, 0U, false);
    zone_target = (uint8_t)(g.zone_target_q8 / 256U);
    assert(zone_target != zone_before);
    zone_before = g.zone_start;
    guard = 0U;
    while ((g.zone_start == zone_before) && (guard < 1000U)) {
        idle(&g, 10U, 0U, false);
        ++guard;
    }
    assert(g.zone_start != zone_before);
    zone_delta = (g.zone_start > zone_before)
        ? ((uint32_t)g.zone_start - (uint32_t)zone_before)
        : ((uint32_t)zone_before - (uint32_t)g.zone_start);
    assert(zone_delta <= 1U);
    guard = 0U;
    idle(&g, 10U, UINT16_MAX, true);
    assert(g.pointer == 0U);
    while ((g.pointer > 0U) && (guard < 1000U)) {
        idle(&g, 10U, UINT16_MAX, true);
        ++guard;
    }
    assert(g.pointer == 0U);
    guard = 0U;
    idle(&g, 10U, 0U, true);
    assert(g.pointer > 0U && g.pointer < 59U);
    while ((g.pointer < 59U) && (guard < 1000U)) {
        idle(&g, 10U, 0U, true);
        ++guard;
    }
    assert(g.pointer == 59U);
    assert(GameView_Format(&g, frame, sizeof(frame)) > 0U);
    assert(strstr(frame, "Turn potentiometer") != NULL);
    Game_Init(&cancel_game, 7U, 0U);
    start(&cancel_game);
    step(&cancel_game, 10U, GAME_BUTTON_ID_CANCEL, GAME_BUTTON_PRESS, 0U, false);
    assert(cancel_game.state == GAME_RESULT);
    assert(cancel_game.failure == GAME_FAIL_CANCEL && cancel_game.score == 0U);
    puts("PASS: full success, amount failure, pour timeout, all-miss failure,");
    puts("heat timeout/invalid ADC, restart statistics, reset, tick wrap,");
    puts("warning input, ADC bounds, rendering capacity, hardware scaffold guard.");
    return 0;
}
