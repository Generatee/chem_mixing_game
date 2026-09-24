#ifndef GAME_VIEW_H
#define GAME_VIEW_H
#include <stddef.h>
#include "game.h"
#define GAME_VIEW_CAPACITY 1024U
/* Full ANSI dashboard for a state change; live updates only redraw active rows. */
size_t GameView_Format(const Game *game, char *buffer, size_t capacity);
size_t GameView_FormatLive(const Game *game, char *buffer, size_t capacity);
bool GameView_IsLive(const Game *game);
#endif
