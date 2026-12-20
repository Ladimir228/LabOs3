CC = gcc
CFLAGS = -std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -O2
LDLIBS = -pthread -lrt

.PHONY: all test clean
all: parent child1 child2

parent child1 child2: %: %.c shared.h
	$(CC) $(CFLAGS) $< -o $@ $(LDLIBS)

# Вторая строка содержит 800 пробелов и пересекает границы нескольких блоков.
test: all
	@set -eu; \
	dir=$$(mktemp -d); \
	trap 'rm -f "$$dir/in" "$$dir/out" "$$dir/expected"; rmdir "$$dir"' EXIT; \
	printf 'HELLO   World\nA%800sB\n\nX\t\t Y  Z' '' > "$$dir/in"; \
	printf 'hello world\na b\n\nx\t\t y z' > "$$dir/expected"; \
	timeout 5 ./parent < "$$dir/in" > "$$dir/out"; \
	cmp "$$dir/expected" "$$dir/out"; \
	timeout 5 ./parent < /dev/null > "$$dir/out"; \
	test ! -s "$$dir/out"; \
	echo 'OK'

clean:
	rm -f parent child1 child2
