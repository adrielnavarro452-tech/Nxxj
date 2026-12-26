TARGET = lowtide
OBJS = main.o
CFLAGS = -O2 -G0 -Wall
LIBS = -lpspaudio -lm
EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = Low Tide
PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
