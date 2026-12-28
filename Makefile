CXX ?= c++
CXXFLAGS ?= -O3 -std=c++17 -Wall -Wextra -Wpedantic
LDLIBS ?= -pthread

.PHONY: all clean test
all: freebuff-knight

freebuff-knight: main.cpp board.hpp book.hpp search.hpp
	$(CXX) $(CXXFLAGS) main.cpp -o $@ $(LDLIBS)

test: freebuff-knight
	@set -eu; test_bin=$$(mktemp "$${TMPDIR:-/tmp}/freebuff-board-test.XXXXXX"); \
		book_bin=$$(mktemp "$${TMPDIR:-/tmp}/freebuff-book-test.XXXXXX"); \
		trap 'rm -f "$$test_bin" "$$book_bin"' EXIT; \
		$(CXX) $(CXXFLAGS) -I. tests/board_test.cpp -o "$$test_bin"; \
		"$$test_bin"; \
		$(CXX) $(CXXFLAGS) -I. tests/book_test.cpp -o "$$book_bin"; \
		"$$book_bin"
	python3 tests/uci_test.py ./freebuff-knight

clean:
	rm -f freebuff-knight
