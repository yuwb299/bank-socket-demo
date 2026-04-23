# Makefile for Bank Socket Demo
# 银行交易报文网络传输演示程序

CC      = gcc
CFLAGS  = -Wall -Wextra -O2 -std=c11 -D_GNU_SOURCE

# 检测平台
ifdef COMSPEC
    # Windows (MinGW)
    LDFLAGS = -lws2_32 -lpthread -liphlpapi
    TARGETS = bank_server.exe bank_client.exe
    RM      = del /Q
else
    # Linux/Unix
    LDFLAGS = -lpthread
    TARGETS = bank_server bank_client
    RM      = rm -f
endif

.PHONY: all clean help

all: $(TARGETS)

# 服务端
bank_server$(EXEEXT): bank_server.c bank_protocol.c bank_protocol.h tcp_state_monitor.h platform_compat.h
	$(CC) $(CFLAGS) -o $@ bank_server.c bank_protocol.c $(LDFLAGS)

# 客户端
bank_client$(EXEEXT): bank_client.c bank_protocol.c bank_protocol.h tcp_state_monitor.h platform_compat.h
	$(CC) $(CFLAGS) -o $@ bank_client.c bank_protocol.c $(LDFLAGS)

clean:
	-$(RM) bank_server.exe bank_client.exe bank_server bank_client *.o

help:
	@echo "银行交易报文网络传输演示程序"
	@echo ""
	@echo "编译: make"
	@echo "清理: make clean"
	@echo ""
	@echo "运行服务端: ./bank_server   (或 bank_server.exe)"
	@echo "运行客户端: ./bank_client [IP] [mode]"
	@echo "  mode: login | query | transfer | interactive (默认)"
	@echo ""
	@echo "示例:"
	@echo "  ./bank_client 127.0.0.1 interactive"
	@echo "  ./bank_client 127.0.0.1 transfer"
