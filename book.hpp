#ifndef FREEBUFF_CHESS_BOOK_HPP
#define FREEBUFF_CHESS_BOOK_HPP

#include "board.hpp"

#include <algorithm>
#include <cstdint>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace chess {

// A deliberately small, original opening repertoire. It contains only main
// principles (central pawns, piece development, king safety), stays well under
// 5 MB, and never overrides a move that is not legal in the current position.
// Entries are looked up by position, so move-order transpositions share lines.
class OpeningBook {
public:
    OpeningBook() {
        // White repertoire.
        add("e2e4 e7e5 g1f3 b8c6 f1b5 a7a6 b5a4 g8f6 e1g1 f8e7 f1e1 b7b5 "
            "a4b3 d7d6 c2c3 e8g8 h2h3 c6a5 b3c2"); // Ruy Lopez
        add("e2e4 e7e5 g1f3 b8c6 f1c4 f8c5 c2c3 g8f6 d2d3 d7d6 e1g1 e8g8 "
            "f1e1 a7a6 a2a4"); // Italian Game
        add("e2e4 e7e5 g1f3 b8c6 d2d4 e5d4 f3d4 f8c5 d4b3 c5b6 b1c3 g8f6 "
            "d1e2 d7d6 c1e3 e8g8 e1c1"); // Scotch Game
        add("e2e4 e7e5 g1f3 b8c6 b1c3 g8f6 f1b5 f8b4 e1g1 e8g8 d2d3 d7d6 "
            "c1g5 b4c3 b2c3 d8e7"); // Four Knights
        add("d2d4 d7d5 c2c4 e7e6 b1c3 g8f6 c1g5 f8e7 e2e3 e8g8 g1f3 h7h6 "
            "g5h4 b7b6"); // Queen's Gambit Declined
        add("d2d4 d7d5 c2c4 c7c6 g1f3 g8f6 b1c3 d5c4 a2a4 c8f5 e2e3 e7e6 "
            "f1c4 f8b4 e1g1 e8g8 d1e2"); // Slav Defence
        add("d2d4 g8f6 c1f4 e7e6 e2e3 d7d5 g1f3 f8d6 f4g3 e8g8 f1d3 c7c5 "
            "c2c3 b8c6 b1d2 b7b6 e1g1"); // London System
        add("g1f3 d7d5 d2d4 g8f6 c2c4 e7e6 b1c3 f8e7 c1g5 e8g8 e2e3 h7h6 "
            "g5h4 b7b6"); // Queen's Gambit via 1.Nf3
        add("c2c4 e7e5 b1c3 g8f6 g2g3 d7d5 c4d5 f6d5 f1g2 d5b6 g1f3 b8c6 "
            "e1g1 f8e7 d2d3 e8g8"); // English Opening
        add("c2c4 e7e5 g1f3 b8c6 b1c3 g8f6 g2g3 f8b4 f1g2 e8g8 e1g1 d7d6 "
            "d2d3"); // English Four Knights
        add("g1f3 d7d5 g2g3 g8f6 f1g2 e7e6 e1g1 f8e7 d2d3 e8g8"); // King's Indian Attack
        add("g2g3 d7d5 f1g2 g8f6 g1f3 e7e6 e1g1 f8e7 d2d3 e8g8"); // 1.g3 setup

        // Black defences against other first moves and common branches.
        add("e2e4 e7e5 b1c3 g8f6 f1c4 f8b4"); // Vienna
        add("e2e4 e7e5 f2f4 e5f4 g1f3 d7d5 f1c4 g8f6"); // King's Gambit
        add("e2e4 e7e5 f1c4 g8f6 d2d3 b8c6 g1f3 f8c5"); // Bishop's Opening
        add("e2e4 e7e5 d1h5 b8c6 f1c4 g8f6 h5f3 f8c5"); // Early queen sortie
        add("e2e4 e7e5 d2d4 e5d4 d1d4 b8c6 d4d1 g8f6"); // Center Game
        add("d2d4 d7d5 g1f3 g8f6 c2c4 e7e6 b1c3 f8e7 c1g5 e8g8"); // Queen's Gambit order
        add("b2b3 e7e5 c1b2 b8c6 e2e3 g8f6 f1b5 f8d6 g1f3 e8g8"); // Larsen setup
        add("f2f4 d7d5 g1f3 g8f6 e2e3 e7e6 f1e2 f8e7 e1g1 e8g8"); // Bird setup
    }

    bool find(const Board& board, Move& move) const {
        const auto found = entries_.find(board.hash());
        if (found == entries_.end()) return false;
        for (const Move& legal : board.legal_moves()) {
            if (legal == found->second) {
                move = legal;
                return true;
            }
        }
        return false;
    }

    size_t size() const { return entries_.size(); }

private:
    std::unordered_map<uint64_t, Move> entries_;

    void add(const std::string& line) {
        Board board = Board::start();
        std::istringstream input(line);
        for (std::string text; input >> text;) {
            const auto legal = board.legal_moves();
            const auto found = std::find_if(legal.begin(), legal.end(), [&](const Move& move) {
                return move.uci() == text;
            });
            if (found == legal.end()) return; // Ignore a malformed line from here on.
            // The first line that reaches a position chooses the repertoire move.
            entries_.emplace(board.hash(), *found);
            board = board.after(*found);
        }
    }
};

} // namespace chess
#endif
