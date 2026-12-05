# STC8G1K08: 8KB flash, 1KB xram. 编译: make    烧录: make flash PORT=/dev/ttyUSB0 (运行后给单片机断电再上电)
PORT ?= /dev/ttyUSB0
CFLAGS = -mmcs51 --model-small --code-size 8192 --iram-size 256 --xram-size 1024 --opt-code-size
all: keys.hex
keys.ihx: main.c stc8g.h
	sdcc $(CFLAGS) -o keys.ihx main.c
keys.hex: keys.ihx
	packihx keys.ihx > keys.hex
flash: keys.hex
	stcgal -P stc8g -p $(PORT) -t 24000 -o reset_pin_enabled=false keys.hex
clean:
	rm -f *.ihx *.hex *.lk *.lst *.map *.mem *.rel *.rst *.sym *.asm *.lnk
# PC 上跑状态机逻辑测试 (gcc), 不需要板子
test:
	gcc -O0 -g -Wall -Wno-unused-function -DHOST_TEST -o test/sim test/sim.c && ./test/sim
# 台架版: 外部电源供相机时用, 不控 PWR_EN, I2C 常开. 烧录: make bench-flash PORT=/dev/ttyUSB1
bench.hex: main.c stc8g.h
	sdcc $(CFLAGS) -DBENCH -o bench.ihx main.c && packihx bench.ihx > bench.hex
bench-flash: bench.hex
	stcgal -P stc8g -p $(PORT) -t 24000 -o reset_pin_enabled=false bench.hex
.PHONY: test gpstest bench-flash
gpstest:
	gcc -O0 -g -Wall -Wno-unused-function -DHOST_TEST -o test/gps_test test/gps_test.c && ./test/gps_test
