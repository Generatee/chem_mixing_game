# Host-only verification. STM32 firmware uses CubeIDE's managed build.
CC = cc
CPPFLAGS = -IApplication/Inc -IDrivers/Board/Inc
CFLAGS = -std=c11 -Wall -Wextra -Werror -Wconversion -Wshadow -pedantic -g
SOURCES = Application/Src/game.c Application/Src/game_view.c Drivers/Board/Src/board.c
.PHONY: test demo clean
build/test_game: $(SOURCES) Tests/test_game.c Application/Inc/game.h Application/Inc/game_view.h Drivers/Board/Inc/board.h
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(SOURCES) Tests/test_game.c -o $@
test: build/test_game
	./build/test_game
demo: build/test_game
	./build/test_game --demo
clean:
	rm -f build/test_game
