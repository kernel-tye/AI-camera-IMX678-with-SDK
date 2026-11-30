CC      ?= gcc
CFLAGS  ?= -std=c99 -O2 -Wall -Wextra -Werror
LDFLAGS ?= -lm

TARGET  := test_emount
SRCS    := emount_proto.c test_emount.c

.PHONY: all test clean

all: $(TARGET)

$(TARGET): $(SRCS) emount_proto.h
	$(CC) $(CFLAGS) -o $@ $(SRCS) $(LDFLAGS)

test: $(TARGET)
	./$(TARGET)

clean:
	rm -f $(TARGET) *.o
