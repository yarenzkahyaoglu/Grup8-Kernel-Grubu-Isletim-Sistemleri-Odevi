# Kullanım:
#   make         programı derler (./uygulama)
#   make tsan    yarış durumu denetimli sürümü derler (./uygulama_tsan)
#   make clean   derleme çıktılarını siler
#
# Çalıştırma: ./uygulama <config dosyası> [log dosyası]

CC      = gcc
CFLAGS  = -std=gnu11 -Wall -Wextra -O2 -g -pthread -Isrc
LDFLAGS = -pthread

# src altındaki bütün .c dosyaları otomatik bulunur; yeni bir modül
# eklendiğinde bu dosyayı değiştirmek gerekmez
SRCS = $(wildcard src/*.c src/common/*.c)

# Her src/x.c dosyası build/x.o olarak derlenir
OBJS      = $(SRCS:src/%.c=build/%.o)
TSAN_OBJS = $(SRCS:src/%.c=build/tsan/%.o)

.PHONY: all tsan clean

all: uygulama

uygulama: $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $^

# ThreadSanitizer: çalışırken kilitsiz ortak erişimleri yakalar
tsan: uygulama_tsan

uygulama_tsan: $(TSAN_OBJS)
	$(CC) $(LDFLAGS) -fsanitize=thread -o $@ $^

# -MMD: hangi .c hangi .h dosyasını kullanıyor bilgisini .d dosyasına yazar,
# böylece bir .h değişince ona bağlı dosyalar yeniden derlenir
build/tsan/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -fsanitize=thread -MMD -MP -c -o $@ $<

build/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<

clean:
	rm -rf build uygulama uygulama_tsan

-include $(OBJS:.o=.d) $(TSAN_OBJS:.o=.d)
