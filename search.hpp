#ifndef FREEBUFF_CHESS_SEARCH_HPP
#define FREEBUFF_CHESS_SEARCH_HPP

#include "board.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <limits>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace chess {

struct SearchLimits {
    int64_t time_ms = 0;       // Hard deadline for one search.
    int64_t soft_time_ms = 0;  // Do not start another depth after this.
    int depth = 0;
    uint64_t nodes = 0;
    bool infinite = false;
    bool restrict_moves = false;
    std::vector<Move> search_moves;
};

// Original, single-threaded chess search. It uses iterative deepening,
// principal-variation search, alpha-beta cutoffs, a position cache, null-move
// pruning, late-move reductions, quiescence, and a tapered handcrafted
// evaluation. Squares contain signed types: pawn=1, knight=2, bishop=3,
// rook=4, queen=5, king=6; positive pieces are White.
class Search {
public:
    using InfoCallback = std::function<void(const std::string&)>;

    Search() : table_(TABLE_SIZE) { clear(); }

    void clear() {
        std::fill(table_.begin(), table_.end(), Entry{});
        for (auto& side : history_scores_) for (auto& from : side) from.fill(0);
        for (auto& pair : killers_) pair = {};
        path_.clear();
        generation_ = 0;
    }

    Move run(const Board& board, const std::vector<uint64_t>& history,
             const SearchLimits& limits, std::atomic<bool>& stop,
             const InfoCallback& info = {}) {
        stop_ = &stop;
        info_ = &info;
        nodes_ = 0;
        node_limit_ = limits.nodes;
        aborted_ = false;
        seldepth_ = 0;
        generation_ = static_cast<uint8_t>(generation_ + 1);
        if (generation_ == 0) generation_ = 1;
        for (auto& pair : killers_) pair = {};

        auto start = Clock::now();
        deadline_ = start;
        soft_deadline_ = start;
        has_deadline_ = limits.time_ms > 0;
        if (has_deadline_) deadline_ += std::chrono::milliseconds(limits.time_ms);
        if (limits.soft_time_ms > 0 && has_deadline_ &&
            limits.soft_time_ms < limits.time_ms) {
            soft_deadline_ = start + std::chrono::milliseconds(limits.soft_time_ms);
        } else {
            soft_deadline_ = deadline_;
        }
        // A bare "go" must not search forever without a clock or another limit.
        if (!has_deadline_ && limits.depth <= 0 && limits.nodes == 0 && !limits.infinite) {
            deadline_ = start + std::chrono::milliseconds(1000);
            soft_deadline_ = start + std::chrono::milliseconds(800);
            has_deadline_ = true;
        }
        // Short clocks are checked more often so a tiny remaining time cannot
        // be overrun before the next periodic clock read.
        time_check_mask_ = 2047;
        if (has_deadline_) {
            if (limits.time_ms <= 25) time_check_mask_ = 0;
            else if (limits.time_ms <= 250) time_check_mask_ = 63;
            else if (limits.time_ms <= 2000) time_check_mask_ = 255;
        }

        path_ = history;
        const uint64_t root_hash = board.hash();
        if (path_.empty() || path_.back() != root_hash) path_.push_back(root_hash);

        auto moves = board.legal_moves();
        if (limits.restrict_moves) {
            moves.erase(std::remove_if(moves.begin(), moves.end(), [&](const Move& move) {
                return std::find(limits.search_moves.begin(), limits.search_moves.end(), move) ==
                       limits.search_moves.end();
            }), moves.end());
        }
        if (moves.empty()) return Move{};
        Move best = moves.front();
        if (should_stop(true)) return best;

        const int max_depth = limits.depth > 0 ? std::min(limits.depth, MAX_PLY - 4) : MAX_PLY - 4;
        for (int depth = 1; depth <= max_depth; ++depth) {
            if (depth > 1 && soft_time_expired()) break;
            order_moves(board, moves, best, 0);
            int alpha = -INF;
            Move iteration_best = moves.front();
            int iteration_score = -INF;
            for (size_t i = 0; i < moves.size(); ++i) {
                if (should_stop()) break;
                const Move& move = moves[i];
                Board child = board.after(move);
                push(child);
                int score;
                if (i == 0) {
                    score = -negamax(child, depth - 1, -INF, INF, 1, true);
                } else {
                    score = -negamax(child, depth - 1, -alpha - 1, -alpha, 1, false);
                    if (!aborted_ && score > alpha) {
                        score = -negamax(child, depth - 1, -INF, -alpha, 1, true);
                    }
                }
                pop();
                if (aborted_) break;
                if (score > iteration_score) {
                    iteration_score = score;
                    iteration_best = move;
                }
                if (score > alpha) alpha = score;
            }
            if (aborted_) break;
            best = iteration_best;
            if (board.halfmove == 0) {
                store(root_hash, depth, score_to_table(iteration_score, 0), EXACT,
                      iteration_best, true);
            }
            report(start, depth, iteration_score);
            if (std::abs(iteration_score) > MATE_THRESHOLD) break;
            if (limits.nodes > 0 && nodes_ >= limits.nodes) break;
        }
        return best;
    }

private:
    using Clock = std::chrono::steady_clock;
    static constexpr int MAX_PLY = 128;
    static constexpr int INF = 32000;
    static constexpr int MATE = 30000;
    static constexpr int MATE_THRESHOLD = MATE - MAX_PLY;
    static constexpr size_t TABLE_SIZE = 1u << 20;
    static constexpr uint32_t TABLE_MASK = static_cast<uint32_t>(TABLE_SIZE - 1);
    static constexpr int HISTORY_MAX = 200000;
    enum Bound : uint8_t { EMPTY, EXACT, LOWER, UPPER };

    struct Entry {
        uint64_t key = 0;
        int score = 0;
        uint16_t move = 0;
        int16_t depth = -1;
        uint8_t bound = EMPTY;
        uint8_t age = 0;
    };

    // Piece-square values are original handcrafted tables in centipawns,
    // written from White's side. Black mirrors the rank (square ^ 56).
    static constexpr int PAWN_MG[64] = {
          0,   0,   0,   0,   0,   0,   0,   0,
          0,   0,   0, -10, -10,   0,   0,   0,
          2,  -2,  -4,   2,   2,  -4,  -2,   2,
          2,   4,   8,  14,  14,   8,   4,   2,
          6,  10,  14,  22,  22,  14,  10,   6,
         18,  24,  32,  42,  42,  32,  24,  18,
         50,  60,  70,  80,  80,  70,  60,  50,
          0,   0,   0,   0,   0,   0,   0,   0
    };
    static constexpr int PAWN_EG[64] = {
          0,   0,   0,   0,   0,   0,   0,   0,
          0,   0,   0,  -6,  -6,   0,   0,   0,
          2,   2,   4,   4,   4,   4,   2,   2,
          6,   6,  10,  12,  12,  10,   6,   6,
         14,  14,  18,  22,  22,  18,  14,  14,
         30,  32,  38,  44,  44,  38,  32,  30,
         70,  78,  85,  95,  95,  85,  78,  70,
          0,   0,   0,   0,   0,   0,   0,   0
    };
    static constexpr int KNIGHT_MG[64] = {
        -50, -35, -25, -20, -20, -25, -35, -50,
        -35, -20,   0,   5,   5,   0, -20, -35,
        -25,   0,  12,  18,  18,  12,   0, -25,
        -20,   5,  18,  24,  24,  18,   5, -20,
        -20,   5,  18,  24,  24,  18,   5, -20,
        -25,   0,  12,  18,  18,  12,   0, -25,
        -35, -20,   0,   5,   5,   0, -20, -35,
        -50, -35, -25, -20, -20, -25, -35, -50
    };
    static constexpr int KNIGHT_EG[64] = {
        -40, -25, -15, -10, -10, -15, -25, -40,
        -25, -10,   0,   5,   5,   0, -10, -25,
        -15,   0,  10,  14,  14,  10,   0, -15,
        -10,   5,  14,  18,  18,  14,   5, -10,
        -10,   5,  14,  18,  18,  14,   5, -10,
        -15,   0,  10,  14,  14,  10,   0, -15,
        -25, -10,   0,   5,   5,   0, -10, -25,
        -40, -25, -15, -10, -10, -15, -25, -40
    };
    static constexpr int BISHOP_MG[64] = {
        -20, -10, -10, -10, -10, -10, -10, -20,
        -10,   0,   0,   0,   0,   0,   0, -10,
        -10,   0,   8,  10,  10,   8,   0, -10,
        -10,   5,  10,  14,  14,  10,   5, -10,
        -10,   5,  10,  14,  14,  10,   5, -10,
        -10,   0,   8,  10,  10,   8,   0, -10,
        -10,   0,   0,   0,   0,   0,   0, -10,
        -20, -10, -10, -10, -10, -10, -10, -20
    };
    static constexpr int BISHOP_EG[64] = {
        -25, -12,  -8,  -6,  -6,  -8, -12, -25,
        -12,  -4,   0,   0,   0,   0,  -4, -12,
         -8,   0,   6,   8,   8,   6,   0,  -8,
         -6,   0,   8,  12,  12,   8,   0,  -6,
         -6,   0,   8,  12,  12,   8,   0,  -6,
         -8,   0,   6,   8,   8,   6,   0,  -8,
        -12,  -4,   0,   0,   0,   0,  -4, -12,
        -25, -12,  -8,  -6,  -6,  -8, -12, -25
    };
    static constexpr int ROOK_MG[64] = {
        -18, -10,  -8,  -6,  -6,  -8, -10, -18,
        -12,  -6,  -4,  -2,  -2,  -4,  -6, -12,
        -10,  -4,  -2,   0,   0,  -2,  -4, -10,
         -8,  -2,   0,   2,   2,   0,  -2,  -8,
         -8,  -2,   0,   2,   2,   0,  -2,  -8,
        -10,  -4,  -2,   0,   0,  -2,  -4, -10,
         -6,   0,   4,   6,   6,   4,   0,  -6,
         -8,  -4,   0,   2,   2,   0,  -4,  -8
    };
    static constexpr int ROOK_EG[64] = {
        -20, -12,  -8,  -6,  -6,  -8, -12, -20,
        -10,  -4,   0,   2,   2,   0,  -4, -10,
         -6,   0,   4,   6,   6,   4,   0,  -6,
         -4,   2,   6,   8,   8,   6,   2,  -4,
         -4,   2,   6,   8,   8,   6,   2,  -4,
         -6,   0,   4,   6,   6,   4,   0,  -6,
          2,   8,  12,  14,  14,  12,   8,   2,
          0,   4,   8,  10,  10,   8,   4,   0
    };
    static constexpr int QUEEN_MG[64] = {
        -10,  -5,  -5,  -3,  -3,  -5,  -5, -10,
         -5,   0,   0,   2,   2,   0,   0,  -5,
         -5,   0,   3,   4,   4,   3,   0,  -5,
         -3,   2,   4,   6,   6,   4,   2,  -3,
         -3,   2,   4,   6,   6,   4,   2,  -3,
         -5,   0,   3,   4,   4,   3,   0,  -5,
         -5,   0,   0,   2,   2,   0,   0,  -5,
        -10,  -5,  -5,  -3,  -3,  -5,  -5, -10
    };
    static constexpr int QUEEN_EG[64] = {
        -12,  -8,  -6,  -4,  -4,  -6,  -8, -12,
         -8,  -2,   0,   2,   2,   0,  -2,  -8,
         -6,   0,   4,   6,   6,   4,   0,  -6,
         -4,   2,   6,   8,   8,   6,   2,  -4,
         -4,   2,   6,   8,   8,   6,   2,  -4,
         -6,   0,   4,   6,   6,   4,   0,  -6,
         -8,  -2,   0,   2,   2,   0,  -2,  -8,
        -12,  -8,  -6,  -4,  -4,  -6,  -8, -12
    };
    static constexpr int KING_MG[64] = {
         20,  24,  10, -15, -20,   5,  24,  20,
         16,  14,   0, -10, -15, -10,   0,  16,
        -15, -20, -25, -30, -30, -25, -20, -15,
        -25, -30, -35, -40, -40, -35, -30, -25,
        -30, -35, -40, -45, -45, -40, -35, -30,
        -35, -40, -45, -50, -50, -45, -40, -35,
        -40, -45, -50, -55, -55, -50, -45, -40,
        -45, -50, -55, -60, -60, -55, -50, -45
    };
    static constexpr int KING_EG[64] = {
        -40, -30, -20, -15, -15, -20, -30, -40,
        -30, -15,  -5,   0,   0,  -5, -15, -30,
        -20,  -5,   8,  12,  12,   8,  -5, -20,
        -15,   0,  12,  18,  18,  12,   0, -15,
        -15,   0,  12,  18,  18,  12,   0, -15,
        -20,  -5,   8,  12,  12,   8,  -5, -20,
        -30, -15,  -5,   0,   0,  -5, -15, -30,
        -40, -30, -20, -15, -15, -20, -30, -40
    };
    static constexpr int PASSED_MG[8] = {0, 0, 5, 10, 20, 35, 60, 0};
    static constexpr int PASSED_EG[8] = {0, 5, 10, 20, 35, 60, 110, 0};

    std::vector<Entry> table_;
    std::array<std::array<Move, 2>, MAX_PLY> killers_{};
    std::array<std::array<std::array<int, 64>, 64>, 2> history_scores_{};
    std::vector<uint64_t> path_;
    std::atomic<bool>* stop_ = nullptr;
    const InfoCallback* info_ = nullptr;
    Clock::time_point deadline_{};
    Clock::time_point soft_deadline_{};
    uint64_t nodes_ = 0;
    uint64_t node_limit_ = 0;
    bool has_deadline_ = false;
    bool aborted_ = false;
    int seldepth_ = 0;
    uint8_t generation_ = 0;
    uint32_t time_check_mask_ = 2047;

    static uint16_t pack(const Move& move) {
        return static_cast<uint16_t>(move.from | (move.to << 6) | (move.promotion << 12));
    }
    static Move unpack(uint16_t packed) {
        return Move{packed & 63, (packed >> 6) & 63, (packed >> 12) & 7};
    }
    static int piece_value(int piece) {
        constexpr int values[] = {0, 100, 320, 330, 500, 900, 0};
        const int p = std::abs(piece);
        return p <= 6 ? values[p] : 0;
    }
    void push(const Board& b) { path_.push_back(b.hash()); }
    void pop() { path_.pop_back(); }

    bool should_stop(bool force = false) {
        if (aborted_) return true;
        if (!force && (nodes_ & time_check_mask_) != 0 && node_limit_ == 0) return false;
        if (stop_->load(std::memory_order_relaxed)) {
            aborted_ = true;
            return true;
        }
        if (node_limit_ && nodes_ >= node_limit_) {
            aborted_ = true;
            return true;
        }
        if (has_deadline_ && Clock::now() >= deadline_) {
            aborted_ = true;
            return true;
        }
        return false;
    }
    bool soft_time_expired() const {
        if (aborted_) return true;
        return has_deadline_ && Clock::now() >= soft_deadline_;
    }

    bool is_draw(const Board& b) const {
        if (b.halfmove >= 100 || b.insufficient_material()) return true;
        // A null-move search node is not on the real game path. Its root is
        // represented by the last real position, so only normal nodes count.
        const uint64_t current = b.hash();
        if (path_.empty() || path_.back() != current) return false;
        const size_t available = std::min(path_.size(),
            static_cast<size_t>(std::max(0, b.halfmove)) + 1);
        int count = 0;
        for (size_t i = path_.size() - available; i < path_.size(); ++i)
            if (path_[i] == current && ++count >= 3) return true;
        return false;
    }
    static bool is_capture(const Board& b, const Move& m) {
        const int piece = b.squares[m.from];
        return b.squares[m.to] != 0 ||
               (std::abs(piece) == 1 && m.to == b.ep && (m.from % 8 != m.to % 8));
    }
    static bool has_non_pawn_material(const Board& b, int side) {
        for (int sq = 0; sq < 64; ++sq) {
            const int p = b.squares[sq] * side;
            if (p >= 2 && p <= 5) return true;
        }
        return false;
    }
    int move_score(const Board& b, const Move& m, const Move& preferred, int ply) const {
        if (m == preferred) return 4000000;
        const bool capture = is_capture(b, m);
        int score = 0;
        if (capture) {
            const int victim = b.squares[m.to] ? piece_value(b.squares[m.to]) : 100;
            score = 2000000 + 16 * victim - piece_value(b.squares[m.from]);
        }
        if (m.promotion) score += 1500000 + piece_value(m.promotion) * 10;
        if (!capture && !m.promotion) {
            if (ply < MAX_PLY && m == killers_[ply][0]) score += 1000000;
            else if (ply < MAX_PLY && m == killers_[ply][1]) score += 900000;
            score += history_scores_[b.side == 1 ? 0 : 1][m.from][m.to];
        }
        return score;
    }
    void order_moves(const Board& b, std::vector<Move>& moves, const Move& preferred, int ply) const {
        struct Scored { Move move; int score; };
        std::array<Scored, 256> scored{};
        const size_t count = std::min(moves.size(), scored.size());
        for (size_t i = 0; i < count; ++i)
            scored[i] = {moves[i], move_score(b, moves[i], preferred, ply)};
        std::sort(scored.begin(), scored.begin() + static_cast<std::ptrdiff_t>(count),
                  [](const Scored& a, const Scored& c) { return a.score > c.score; });
        for (size_t i = 0; i < count; ++i) moves[i] = scored[i].move;
    }
    void store(uint64_t key, int depth, int score, Bound bound, const Move& best, bool allow_score) {
        Entry& e = table_[key & TABLE_MASK];
        const bool same = e.key == key;
        const bool occupied = e.key != 0 || e.bound != EMPTY || e.move != 0;
        if (!same) {
            if (occupied && e.age == generation_ && e.depth > depth + 3) return;
            e = Entry{};
            e.key = key;
            e.age = generation_;
        }
        e.age = generation_;
        if (best.from != best.to || best.promotion) e.move = pack(best);
        if (allow_score && (e.bound == EMPTY || depth >= e.depth || bound == EXACT)) {
            e.score = score;
            e.depth = static_cast<int16_t>(depth);
            e.bound = bound;
        }
    }
    static int score_to_table(int score, int ply) {
        if (score > MATE_THRESHOLD) return score + ply;
        if (score < -MATE_THRESHOLD) return score - ply;
        return score;
    }
    static int score_from_table(int score, int ply) {
        if (score > MATE_THRESHOLD) return score - ply;
        if (score < -MATE_THRESHOLD) return score + ply;
        return score;
    }

    static int evaluate(const Board& b) {
        int mg = 0, eg = 0, non_pawn_material = 0;
        std::array<std::array<int, 8>, 2> pawn_files{};
        std::array<int, 2> bishops{};
        for (int sq = 0; sq < 64; ++sq) {
            const int p = b.squares[sq];
            if (!p) continue;
            const int type = std::abs(p), side = p > 0 ? 0 : 1;
            if (type >= 2 && type <= 5) non_pawn_material += piece_value(type);
            if (type == 1) ++pawn_files[side][sq % 8];
            if (type == 3) ++bishops[side];
        }
        const int phase = std::min(6400, non_pawn_material);

        for (int sq = 0; sq < 64; ++sq) {
            const int p = b.squares[sq];
            if (!p) continue;
            const int type = std::abs(p), sign = p > 0 ? 1 : -1, side = p > 0 ? 0 : 1;
            const int file = sq % 8;
            const int relative_rank = side == 0 ? sq / 8 : 7 - sq / 8;
            const int mirrored = side == 0 ? sq : sq ^ 56;
            int mg_value = piece_value(type) + (type == 1 ? PAWN_MG[mirrored] :
                           type == 2 ? KNIGHT_MG[mirrored] : type == 3 ? BISHOP_MG[mirrored] :
                           type == 4 ? ROOK_MG[mirrored] : type == 5 ? QUEEN_MG[mirrored] : KING_MG[mirrored]);
            int eg_value = piece_value(type) + (type == 1 ? PAWN_EG[mirrored] :
                           type == 2 ? KNIGHT_EG[mirrored] : type == 3 ? BISHOP_EG[mirrored] :
                           type == 4 ? ROOK_EG[mirrored] : type == 5 ? QUEEN_EG[mirrored] : KING_EG[mirrored]);

            if (type == 1) {
                if (pawn_files[side][file] > 1) { mg_value -= 12; eg_value -= 18; }
                const bool isolated = (file == 0 || pawn_files[side][file - 1] == 0) &&
                                      (file == 7 || pawn_files[side][file + 1] == 0);
                const bool connected = (file > 0 && pawn_files[side][file - 1] > 0) ||
                                       (file < 7 && pawn_files[side][file + 1] > 0);
                if (isolated) { mg_value -= 12; eg_value -= 8; }
                if (connected) { mg_value += 8; eg_value += 6; }
                bool passed = true;
                for (int df = -1; df <= 1 && passed; ++df) {
                    const int f = file + df;
                    if (f < 0 || f > 7) continue;
                    for (int r = relative_rank + 1; r < 8; ++r) {
                        const int actual_rank = sign == 1 ? r : 7 - r;
                        if (b.squares[actual_rank * 8 + f] == -sign) { passed = false; break; }
                    }
                }
                if (passed) { mg_value += PASSED_MG[relative_rank]; eg_value += PASSED_EG[relative_rank]; }
            } else if (type == 3) {
                if (bishops[side] >= 2) { mg_value += 12; eg_value += 18; }
            } else if (type == 4) {
                const bool own_open = pawn_files[side][file] == 0;
                const bool enemy_open = pawn_files[1 - side][file] == 0;
                if (own_open && enemy_open) { mg_value += 18; eg_value += 12; }
                else if (own_open) { mg_value += 9; eg_value += 6; }
                if (relative_rank == 6) { mg_value += 12; eg_value += 22; }
            }
            mg += sign * mg_value;
            eg += sign * eg_value;
        }

        // In the middlegame, reward a king whose pawns shield it and punish
        // open files next to a king that has not moved up the board.
        for (int side = 0; side < 2; ++side) {
            const int sign = side == 0 ? 1 : -1;
            const int king_sq = b.king_sq[side];
            if (king_sq < 0 || king_sq >= 64) continue;
            const int relative_rank = side == 0 ? king_sq / 8 : 7 - king_sq / 8;
            if (relative_rank > 1) continue;
            const int king_file = king_sq % 8;
            for (int df = -1; df <= 1; ++df) {
                const int f = king_file + df;
                if (f < 0 || f > 7) continue;
                int shield = 0;
                for (int dr = 1; dr <= 2; ++dr) {
                    const int r = relative_rank + dr;
                    if (r > 7) continue;
                    const int actual_rank = side == 0 ? r : 7 - r;
                    if (b.squares[actual_rank * 8 + f] == sign) shield += dr == 1 ? 10 : 5;
                }
                if (!shield) {
                    const int penalty = pawn_files[side][f] == 0
                        ? (pawn_files[1 - side][f] == 0 ? 14 : 7) : 6;
                    mg += sign * (-penalty);
                }
                mg += sign * shield;
            }
        }

        const int blended = (mg * phase + eg * (6400 - phase)) / 6400;
        return blended * b.side + 10 * b.side; // small first-move bonus
    }

    void report(Clock::time_point start, int depth, int score) const {
        if (!info_ || !*info_) return;
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            Clock::now() - start).count();
        std::ostringstream out;
        out << "depth " << depth << " seldepth " << seldepth_ << " score ";
        if (std::abs(score) > MATE_THRESHOLD) {
            const bool winning = score > 0;
            const int plies = winning ? MATE - score : MATE + score;
            const int moves = (plies + 1) / 2;
            out << "mate " << (winning ? moves : -moves);
        } else {
            out << "cp " << score;
        }
        out << " nodes " << nodes_ << " time " << elapsed;
        if (elapsed > 0) out << " nps " << (nodes_ * 1000 / static_cast<uint64_t>(elapsed));
        (*info_)(out.str());
    }

    int quiescence(const Board& b, int alpha, int beta, int ply) {
        if (should_stop()) return 0;
        ++nodes_;
        if (ply > seldepth_) seldepth_ = ply;
        const bool check = b.in_check();
        if (is_draw(b)) {
            if (check && b.legal_moves().empty()) return -MATE + ply;
            return 0;
        }
        auto moves = b.legal_moves();
        if (moves.empty()) return check ? -MATE + ply : 0;
        if (ply >= MAX_PLY - 2) return evaluate(b);

        int best = -INF;
        if (!check) {
            best = evaluate(b);
            if (best >= beta) return best;
            if (best > alpha) alpha = best;
            moves.erase(std::remove_if(moves.begin(), moves.end(), [&](const Move& move) {
                return !is_capture(b, move) && !move.promotion;
            }), moves.end());
            if (moves.empty()) return best;
        }
        order_moves(b, moves, Move{}, ply);
        for (const Move& move : moves) {
            if (should_stop()) return 0;
            Board child = b.after(move);
            push(child);
            const int score = -quiescence(child, -beta, -alpha, ply + 1);
            pop();
            if (aborted_) return 0;
            if (score > best) best = score;
            if (score > alpha) alpha = score;
            if (alpha >= beta) break;
        }
        return best;
    }

    int negamax(const Board& b, int depth, int alpha, int beta, int ply, bool pv_node) {
        if (depth <= 0) return quiescence(b, alpha, beta, ply);
        if (should_stop()) return 0;
        ++nodes_;
        if (ply > seldepth_) seldepth_ = ply;
        const bool check = b.in_check();
        if (is_draw(b)) {
            if (check && b.legal_moves().empty()) return -MATE + ply;
            return 0;
        }
        if (ply >= MAX_PLY - 2) {
            auto moves = b.legal_moves();
            return moves.empty() ? (check ? -MATE + ply : 0) : evaluate(b);
        }

        const uint64_t key = b.hash();
        Entry& entry = table_[key & TABLE_MASK];
        Move preferred{};
        if (entry.key == key && entry.bound != EMPTY) {
            if (entry.move) preferred = unpack(entry.move);
            // The cache score is used only at a position reset by a pawn move
            // or capture. Earlier history cannot repeat after such a move, so
            // the cached value is independent of the path that reached it.
            if (b.halfmove == 0 && entry.depth >= depth) {
                const int cached = score_from_table(entry.score, ply);
                if (entry.bound == EXACT || (entry.bound == LOWER && cached >= beta) ||
                    (entry.bound == UPPER && cached <= alpha)) return cached;
            }
        }

        auto moves = b.legal_moves();
        if (moves.empty()) return check ? -MATE + ply : 0;
        order_moves(b, moves, preferred, ply);

        const int original_alpha = alpha;
        int best_score = -INF;
        Move best_move = moves.front();
        int static_eval = 0;

        if (!pv_node && !check) {
            static_eval = evaluate(b);
            const bool non_pawn = has_non_pawn_material(b, b.side);
            if (non_pawn && depth >= 3 && static_eval >= beta) {
                Board null_board = b;
                null_board.side = -b.side;
                null_board.ep = -1;
                null_board.halfmove = b.halfmove < std::numeric_limits<int>::max() ? b.halfmove + 1 : b.halfmove;
                if (b.side == -1 && null_board.fullmove < std::numeric_limits<int>::max()) ++null_board.fullmove;
                const int reduction = 2 + depth / 6;
                const int null_score = -negamax(null_board, depth - 1 - reduction,
                                                -beta, -beta + 1, ply + 1, false);
                if (aborted_) return 0;
                if (null_score >= beta)
                    return null_score < MATE_THRESHOLD ? null_score : beta;
            }
            // Shallow reverse-futility cutoff, limited to positions with pieces.
            if (non_pawn && depth <= 3 && beta < MATE_THRESHOLD &&
                static_eval - 140 * depth >= beta) return static_eval;
        }

        for (size_t i = 0; i < moves.size(); ++i) {
            if (should_stop()) return 0;
            const Move& move = moves[i];
            const bool quiet = !is_capture(b, move) && !move.promotion;
            Board child = b.after(move);
            push(child);
            const int new_depth = depth - 1;
            int score;
            if (i == 0) {
                score = -negamax(child, new_depth, -beta, -alpha, ply + 1, pv_node);
            } else {
                int reduction = 0;
                if (depth >= 3 && i >= 3 && quiet && !check) {
                    const bool gives_check = child.in_check();
                    if (!gives_check) {
                        reduction = 1;
                        if (i >= 8) ++reduction;
                        if (!pv_node && depth >= 6 && i >= 16) ++reduction;
                        if (pv_node) reduction = 1;
                        reduction = std::min(reduction, std::max(0, new_depth - 1));
                    }
                }
                score = -negamax(child, new_depth - reduction, -alpha - 1, -alpha,
                                 ply + 1, false);
                if (!aborted_ && score > alpha && reduction > 0) {
                    score = -negamax(child, new_depth, -alpha - 1, -alpha, ply + 1, false);
                }
                if (!aborted_ && score > alpha && score < beta) {
                    score = -negamax(child, new_depth, -beta, -alpha, ply + 1, true);
                }
            }
            pop();
            if (aborted_) return 0;
            if (score > best_score) {
                best_score = score;
                best_move = move;
            }
            if (score > alpha) {
                alpha = score;
                if (alpha >= beta) {
                    if (quiet) {
                        if (!(killers_[ply][0] == move)) {
                            killers_[ply][1] = killers_[ply][0];
                            killers_[ply][0] = move;
                        }
                        int& history = history_scores_[b.side == 1 ? 0 : 1][move.from][move.to];
                        history = std::min(HISTORY_MAX, history + depth * depth * 8);
                    }
                    break;
                }
            }
        }

        const Bound bound = best_score <= original_alpha ? UPPER :
                            (best_score >= beta ? LOWER : EXACT);
        store(key, depth, score_to_table(best_score, ply), bound, best_move, b.halfmove == 0);
        return best_score;
    }
};

} // namespace chess
#endif
