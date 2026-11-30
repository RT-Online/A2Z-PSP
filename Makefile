TARGET = a2zpsp
OBJS = src/main.o src/screen.o src/catalog.o src/categories.o src/metadata.o src/order.o src/text.o \
       src/storage.o src/storage_import.o

CFLAGS = -O2 -std=gnu11 -Wall -Wextra -Wformat=2
LIBS = -lpsppower -llz4 -lz
BUILD_PRX = 1
PSP_FW_VERSION = 660
EXTRA_TARGETS = EBOOT.PBP
PSP_EBOOT_TITLE = A2Z PSP
PSP_EBOOT_ICON = assets/ICON0.png

PSPSDK := $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak

src/screen.o: src/font_data.inc
src/main.o src/catalog.o src/categories.o src/order.o: src/catalog.h
src/main.o src/catalog.o src/categories.o: src/categories.h
