CC      = gcc
CFLAGS  = -O2 -Wall -Wextra
LIBS    = -lOSMesa -lGLU -lGL -lpng -lm

cube: cube.c
	$(CC) $(CFLAGS) -o cube cube.c $(LIBS)

clean:
	rm -f cube cube.png

.PHONY: clean
