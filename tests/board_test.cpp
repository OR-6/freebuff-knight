#include "board.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <set>
#include <string>

using chess::Board;
using chess::Move;

namespace {
void require(bool value, const std::string& message) {
    if (!value) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
Board fen(const std::string& value) {
    Board result;
    require(Board::from_fen(value, result), "valid FEN rejected: " + value);
    return result;
}
std::set<std::string> moves(const Board& board) {
    std::set<std::string> result;
    for (const auto& move : board.legal_moves())
        require(result.insert(move.uci()).second, "duplicate move: " + move.uci());
    return result;
}
Board play(const Board& board, const std::string& text) {
    for (const auto& move : board.legal_moves()) if (move.uci() == text) return board.after(move);
    require(false, "expected legal move: " + text);
    return board;
}
uint64_t perft(const Board& board, int depth) {
    if (depth == 0) return 1;
    uint64_t total = 0;
    for (const auto& move : board.legal_moves()) total += perft(board.after(move), depth - 1);
    return total;
}
void check_perft(const std::string& name, const Board& board, const std::initializer_list<uint64_t>& expected) {
    int depth = 1;
    for (uint64_t count : expected) {
        uint64_t actual = perft(board, depth);
        require(actual == count, name + " depth " + std::to_string(depth) + ": expected " +
                std::to_string(count) + ", got " + std::to_string(actual));
        ++depth;
    }
}
}

int main() {
    // Standard published perft positions: start, Kiwipete, and a pawn endgame.
    check_perft("start", Board::start(), {20, 400, 8902, 197281});
    check_perft("Kiwipete", fen("r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1"),
                {48, 2039, 97862});
    check_perft("pawn endgame", fen("8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1"),
                {14, 191, 2812, 43238});

    Board castle = fen("r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1");
    require(moves(castle).count("e1g1") && moves(castle).count("e1c1"), "both white castles available");
    Board after_castle = play(castle, "e1g1");
    require(after_castle.squares[6] == 6 && after_castle.squares[5] == 4 &&
            after_castle.squares[4] == 0 && after_castle.squares[7] == 0 &&
            !(after_castle.castling & 3), "castling moves rook and clears rights");
    Board attacked = fen("4kr2/8/8/8/8/8/8/R3K2R w KQ - 0 1");
    require(!moves(attacked).count("e1g1") && moves(attacked).count("e1c1"), "cannot castle through check");
    Board rook_capture = play(castle, "a1a8");
    require(!(rook_capture.castling & 2) && !(rook_capture.castling & 8), "rook move and capture clear castling rights");

    Board ep = fen("4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1");
    require(moves(ep).count("e5d6"), "legal en passant available");
    Board after_ep = play(ep, "e5d6");
    require(after_ep.squares[43] == 1 && after_ep.squares[35] == 0 && after_ep.squares[36] == 0 &&
            after_ep.ep == -1 && after_ep.halfmove == 0, "en passant removes captured pawn and resets clock");
    Board pinned_ep = fen("k3r3/8/8/3pP3/8/8/8/4K3 w - d6 0 1");
    require(!moves(pinned_ep).count("e5d6"), "en passant cannot expose king to check");
    Board pinned_no_ep = fen("k3r3/8/8/3pP3/8/8/8/4K3 w - - 0 1");
    require(pinned_ep.hash() == pinned_no_ep.hash(), "uncapturable en passant does not change repetition hash");
    require(ep.hash() != fen("4k3/8/8/3pP3/8/8/8/4K3 w - - 0 1").hash(), "capturable en passant changes repetition hash");

    Board promotion = fen("4k2r/6P1/8/8/8/8/8/4K3 w - - 0 1");
    auto promotion_moves = moves(promotion);
    for (char p : std::string("nbrq")) {
        require(promotion_moves.count(std::string("g7g8") + p), "quiet promotion option");
        require(promotion_moves.count(std::string("g7h8") + p), "capture promotion option");
    }
    require(play(promotion, "g7h8n").squares[63] == 2, "underpromotion creates correct piece");
    require(!promotion_moves.count("g7g8"), "promotion requires a piece");

    Board initial = Board::start();
    Board before = initial;
    require(!Board::from_fen("invalid fen", initial) && initial.hash() == before.hash(), "invalid FEN leaves board unchanged");
    require(moves(fen("7k/6Q1/6K1/8/8/8/8/8 b - - 0 1")).empty(), "checkmate has no legal moves");
    require(moves(fen("7k/5Q2/6K1/8/8/8/8/8 b - - 0 1")).empty(), "stalemate has no legal moves");
    std::cout << "Board checks passed (perft, castling, en passant, promotion, FEN, terminal positions).\n";
}
