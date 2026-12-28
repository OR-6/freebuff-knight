#include "book.hpp"

#include <cstdlib>
#include <iostream>
#include <string>

using chess::Board;
using chess::Move;

namespace {
void require(bool value, const std::string& message) {
    if (!value) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
}

int main() {
    chess::OpeningBook book;
    require(book.size() == 180, "all 20 opening lines should add their 180 unique positions");
    Board board = Board::start();
    Move move;
    require(book.find(board, move) && move.uci() == "e2e4", "White starts with a central pawn");
    int plies = 0;
    while (book.find(board, move)) {
        bool legal = false;
        for (const Move& candidate : board.legal_moves()) legal |= candidate == move;
        require(legal, "book returned a move that is not legal");
        board = board.after(move);
        ++plies;
    }
    require(plies == 19, "book self-play reaches the end of the first prepared line");
    std::cout << "Opening book checks passed (180 positions, legal book self-play).\n";
}
