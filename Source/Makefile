TARGET = fullview
OBJS = main.o
CFLAGS = -O2 -G0 -Wall -fno-pic
BUILD_PRX = 1
PRX_EXPORTS = exports.exp
USE_KERNEL_LIBS = 1
USE_KERNEL_LIBC = 1
PSP_FW_VERSION = 661
LDFLAGS = -nostartfiles
LIBS = -lpspsystemctrl_kernel
PSPSDK = $(shell psp-config --pspsdk-path)
include $(PSPSDK)/lib/build.mak
