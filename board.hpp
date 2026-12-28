#ifndef FREEBUFF_CHESS_BOARD_HPP
#define FREEBUFF_CHESS_BOARD_HPP

#include <array>
#include <cctype>
#include <cstdint>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

namespace chess {

struct Move {
    int from = 0, to = 0, promotion = 0;

    std::string uci() const {
        std::string s;
        s += char('a' + from % 8);
        s += char('1' + from / 8);
        s += char('a' + to % 8);
        s += char('1' + to / 8);
        if (promotion) {
            static constexpr char names[] = "  nbrq";
            if (promotion >= 2 && promotion <= 5) s += names[promotion];
        }
        return s;
    }
    bool operator==(const Move& other) const {
        return from == other.from && to == other.to && promotion == other.promotion;
    }
};

struct Board {
    std::array<int, 64> squares{};
    int side = 1;
    int castling = 0;
    int ep = -1;
    int halfmove = 0;
    int fullmove = 1;
    // Cached king squares (a1=0); kept in sync by construction and after().
    int king_sq[2] = {4, 60};

    static Board start() {
        Board b;
        const int back[] = {4, 2, 3, 5, 6, 3, 2, 4};
        for (int f = 0; f < 8; ++f) {
            b.squares[f] = back[f];
            b.squares[8 + f] = 1;
            b.squares[48 + f] = -1;
            b.squares[56 + f] = -back[f];
        }
        b.castling = 15;
        b.king_sq[0] = 4;
        b.king_sq[1] = 60;
        return b;
    }

    // Reject malformed FEN without changing the destination board.
    static bool from_fen(const std::string& fen, Board& result) {
        std::istringstream in(fen);
        std::string placement, active, rights, en_passant, half, full, extra;
        if (!(in >> placement >> active >> rights >> en_passant >> half >> full) || (in >> extra)) return false;
        Board b;
        int rank = 7, file = 0, white_king = 0, black_king = 0;
        bool previous_empty_count = false;
        for (char c : placement) {
            if (c == '/') {
                if (file != 8 || rank == 0) return false;
                --rank; file = 0; previous_empty_count = false;
                continue;
            }
            if (c >= '1' && c <= '8') {
                if (previous_empty_count) return false;
                previous_empty_count = true;
                file += c - '0';
                if (file > 8) return false;
                continue;
            }
            previous_empty_count = false;
            int piece = 0;
            switch (std::tolower(static_cast<unsigned char>(c))) {
                case 'p': piece = 1; break;
                case 'n': piece = 2; break;
                case 'b': piece = 3; break;
                case 'r': piece = 4; break;
                case 'q': piece = 5; break;
                case 'k': piece = 6; break;
                default: return false;
            }
            if (file >= 8 || (piece == 1 && (rank == 0 || rank == 7))) return false;
            if (std::islower(static_cast<unsigned char>(c))) piece = -piece;
            b.squares[rank * 8 + file] = piece;
            if (piece == 6) b.king_sq[0] = rank * 8 + file;
            if (piece == -6) b.king_sq[1] = rank * 8 + file;
            ++file;
            white_king += piece == 6;
            black_king += piece == -6;
        }
        if (rank != 0 || file != 8 || white_king != 1 || black_king != 1) return false;
        if (active == "w") b.side = 1;
        else if (active == "b") b.side = -1;
        else return false;
        if (rights != "-") {
            if (rights.empty()) return false;
            for (char c : rights) {
                int bit = c == 'K' ? 1 : c == 'Q' ? 2 : c == 'k' ? 4 : c == 'q' ? 8 : 0;
                if (!bit || (b.castling & bit)) return false;
                b.castling |= bit;
            }
        }
        if (en_passant != "-") {
            if (en_passant.size() != 2 || en_passant[0] < 'a' || en_passant[0] > 'h' ||
                en_passant[1] != (b.side == 1 ? '6' : '3')) return false;
            b.ep = (en_passant[1] - '1') * 8 + en_passant[0] - 'a';
            if (b.squares[b.ep] != 0 || b.squares[b.ep - 8 * b.side] != -b.side ||
                b.squares[b.ep + 8 * b.side] != 0) return false;
        }
        auto number = [](const std::string& s, int& value) {
            if (s.empty()) return false;
            int n = 0;
            for (char c : s) {
                if (c < '0' || c > '9' || n > (std::numeric_limits<int>::max() - (c - '0')) / 10) return false;
                n = n * 10 + (c - '0');
            }
            value = n;
            return true;
        };
        if (!number(half, b.halfmove) || !number(full, b.fullmove) || b.fullmove < 1) return false;
        result = b;
        return true;
    }

    bool attacked(int sq, int by_side) const {
        const int f = sq % 8, r = sq / 8;
        const int pawn_rank = r - by_side;
        if (pawn_rank >= 0 && pawn_rank < 8) {
            if (f > 0 && squares[pawn_rank * 8 + f - 1] == by_side) return true;
            if (f < 7 && squares[pawn_rank * 8 + f + 1] == by_side) return true;
        }
        static constexpr int knight[8][2] = {{1,2},{2,1},{2,-1},{1,-2},{-1,-2},{-2,-1},{-2,1},{-1,2}};
        for (const auto& d : knight) {
            int x = f + d[0], y = r + d[1];
            if (x >= 0 && x < 8 && y >= 0 && y < 8 && squares[y * 8 + x] == by_side * 2) return true;
        }
        static constexpr int dirs[8][2] = {{1,0},{-1,0},{0,1},{0,-1},{1,1},{1,-1},{-1,1},{-1,-1}};
        for (int i = 0; i < 8; ++i) {
            int x = f + dirs[i][0], y = r + dirs[i][1], distance = 1;
            while (x >= 0 && x < 8 && y >= 0 && y < 8) {
                int p = squares[y * 8 + x];
                if (p) {
                    if (p == by_side * 5 || (i < 4 && p == by_side * 4) ||
                        (i >= 4 && p == by_side * 3) || (distance == 1 && p == by_side * 6)) return true;
                    break;
                }
                x += dirs[i][0]; y += dirs[i][1]; ++distance;
            }
        }
        return false;
    }

    bool in_check() const {
        const int sq = king_sq[side == 1 ? 0 : 1];
        return sq < 0 || sq >= 64 || squares[sq] != side * 6 || attacked(sq, -side);
    }

    // The caller supplies a legal move generated by legal_moves().
    Board after(const Move& m) const {
        Board b = *this;
        const int p = squares[m.from], kind = p * side;
        const int captured = squares[m.to];
        b.squares[m.from] = 0;
        b.squares[m.to] = m.promotion ? side * m.promotion : p;
        if (kind == 1 && m.to == ep && captured == 0 && m.from % 8 != m.to % 8)
            b.squares[m.to - 8 * side] = 0;
        if (kind == 6 && (m.to - m.from == 2 || m.to - m.from == -2)) {
            const int rank = m.from / 8 * 8;
            if (m.to > m.from) { b.squares[rank + 5] = b.squares[rank + 7]; b.squares[rank + 7] = 0; }
            else { b.squares[rank + 3] = b.squares[rank]; b.squares[rank] = 0; }
        }
        if (kind == 6) {
            b.castling &= side == 1 ? ~3 : ~12;
            b.king_sq[side == 1 ? 0 : 1] = m.to;
        }
        if (m.from == 0 || m.to == 0) b.castling &= ~2;
        if (m.from == 7 || m.to == 7) b.castling &= ~1;
        if (m.from == 56 || m.to == 56) b.castling &= ~8;
        if (m.from == 63 || m.to == 63) b.castling &= ~4;
        b.ep = kind == 1 && (m.to - m.from == 16 || m.to - m.from == -16) ? (m.from + m.to) / 2 : -1;
        b.halfmove = (kind == 1 || captured != 0) ? 0 : (halfmove < std::numeric_limits<int>::max() ? halfmove + 1 : halfmove);
        if (side == -1 && b.fullmove < std::numeric_limits<int>::max()) ++b.fullmove;
        b.side = -side;
        return b;
    }

    std::vector<Move> legal_moves() const {
        std::vector<Move> pseudo;
        pseudo.reserve(64);
        auto add_pawn = [&](int from, int to) {
            if (to / 8 == 0 || to / 8 == 7) {
                for (int p = 2; p <= 5; ++p) pseudo.push_back({from, to, p});
            } else pseudo.push_back({from, to, 0});
        };
        static constexpr int knight[8][2] = {{1,2},{2,1},{2,-1},{1,-2},{-1,-2},{-2,-1},{-2,1},{-1,2}};
        static constexpr int dirs[8][2] = {{1,0},{-1,0},{0,1},{0,-1},{1,1},{1,-1},{-1,1},{-1,-1}};
        for (int from = 0; from < 64; ++from) {
            const int kind = squares[from] * side, f = from % 8, r = from / 8;
            if (kind <= 0) continue;
            if (kind == 1) {
                int next = from + 8 * side;
                if (next >= 0 && next < 64 && squares[next] == 0) {
                    add_pawn(from, next);
                    int twice = from + 16 * side;
                    if (r == (side == 1 ? 1 : 6) && squares[twice] == 0) pseudo.push_back({from, twice, 0});
                }
                for (int df : {-1, 1}) {
                    int x = f + df, y = r + side;
                    if (x < 0 || x >= 8 || y < 0 || y >= 8) continue;
                    int to = y * 8 + x, target = squares[to] * side;
                    if ((target < 0 && target != -6) || (to == ep && squares[to] == 0 && squares[to - 8 * side] == -side)) add_pawn(from, to);
                }
            } else if (kind == 2) {
                for (const auto& d : knight) {
                    int x = f + d[0], y = r + d[1];
                    if (x >= 0 && x < 8 && y >= 0 && y < 8) {
                        int to = y * 8 + x, target = squares[to] * side;
                        if (target <= 0 && target != -6) pseudo.push_back({from, to, 0});
                    }
                }
            } else if (kind >= 3 && kind <= 6) {
                int begin = kind == 3 ? 4 : 0, end = kind == 4 ? 4 : 8;
                for (int i = begin; i < end; ++i) {
                    int x = f + dirs[i][0], y = r + dirs[i][1];
                    while (x >= 0 && x < 8 && y >= 0 && y < 8) {
                        int to = y * 8 + x, target = squares[to] * side;
                        if (target > 0) break;
                        if (target != -6) pseudo.push_back({from, to, 0});
                        if (target != 0 || kind == 6) break;
                        x += dirs[i][0]; y += dirs[i][1];
                    }
                }
                if (kind == 6 && from == (side == 1 ? 4 : 60) && !attacked(from, -side)) {
                    const int home = side == 1 ? 0 : 56, king_right = side == 1 ? 1 : 4, queen_right = side == 1 ? 2 : 8;
                    if ((castling & king_right) && squares[home + 7] == side * 4 && !squares[home + 5] && !squares[home + 6] &&
                        !attacked(home + 5, -side) && !attacked(home + 6, -side)) pseudo.push_back({from, home + 6, 0});
                    if ((castling & queen_right) && squares[home] == side * 4 && !squares[home + 1] && !squares[home + 2] && !squares[home + 3] &&
                        !attacked(home + 3, -side) && !attacked(home + 2, -side)) pseudo.push_back({from, home + 2, 0});
                }
            }
        }
        std::vector<Move> legal;
        legal.reserve(pseudo.size());
        for (const Move& move : pseudo) {
            Board next = after(move);
            next.side = side;
            if (!next.in_check()) legal.push_back(move);
        }
        return legal;
    }

    // Zobrist keys are generated from a fixed seed, not from process randomness.
    uint64_t hash() const {
        struct Keys {
            uint64_t piece[12][64], castle[16], enpassant[8], turn;
            static uint64_t next(uint64_t& state) {
                uint64_t z = (state += UINT64_C(0x9e3779b97f4a7c15));
                z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
                z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
                return z ^ (z >> 31);
            }
            Keys() {
                uint64_t state = UINT64_C(0x6672656562756666);
                for (auto& row : piece) for (auto& k : row) k = next(state);
                for (auto& k : castle) k = next(state);
                for (auto& k : enpassant) k = next(state);
                turn = next(state);
            }
        };
        static const Keys keys;
        uint64_t h = keys.castle[castling & 15];
        if (side == -1) h ^= keys.turn;
        for (int sq = 0; sq < 64; ++sq) {
            int p = squares[sq];
            if (p) h ^= keys.piece[p > 0 ? p - 1 : 6 - p - 1][sq];
        }
        // En passant only distinguishes positions if a legal capture exists.
        if (ep >= 0 && ep < 64 && ep - 8 * side >= 0 && ep - 8 * side < 64 &&
            squares[ep] == 0 && squares[ep - 8 * side] == -side) {
            int r = ep / 8 - side, f = ep % 8;
            if (r >= 0 && r < 8) for (int df : {-1, 1}) {
                int file = f + df;
                if (file < 0 || file >= 8) continue;
                int from = r * 8 + file;
                if (squares[from] == side) {
                    Board next = after({from, ep, 0});
                    next.side = side;
                    if (!next.in_check()) { h ^= keys.enpassant[f]; break; }
                }
            }
        }
        return h;
    }

    bool insufficient_material() const {
        int minors = 0, knights = 0, bishop_color = -1;
        bool bishops_same_color = true;
        for (int sq = 0; sq < 64; ++sq) {
            int p = squares[sq];
            if (p < 0) p = -p;
            if (p == 1 || p == 4 || p == 5) return false;
            if (p == 2) { ++minors; ++knights; }
            if (p == 3) {
                ++minors;
                int color = (sq / 8 + sq % 8) & 1;
                if (bishop_color == -1) bishop_color = color;
                else if (bishop_color != color) bishops_same_color = false;
            }
        }
        return minors <= 1 || (knights == 0 && bishops_same_color);
    }
};

} // namespace chess
#endif
