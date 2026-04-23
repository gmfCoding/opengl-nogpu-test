CC     = gcc
CFLAGS = -O2 -Wall -Wextra -std=gnu11

SRCS   = cube.c server.c
OBJS   = $(SRCS:.c=.o)
LIBS   = -lOSMesa -lGLU -lGL -ljpeg -lpthread -lm

cube: $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LIBS)

cube.o:   cube.c   server.h
server.o: server.c server.h

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f cube cube.png $(OBJS)

.PHONY: clean
