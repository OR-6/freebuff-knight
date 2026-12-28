#include "board.hpp"
#include "book.hpp"
#include "search.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <limits>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

using chess::Board;
using chess::Move;

std::mutex output_mutex;

void output(const std::string& line) {
    std::lock_guard<std::mutex> lock(output_mutex);
    std::cout << line << std::endl;
}

bool number(const std::string& text, int64_t& value) {
    if (text.empty()) return false;
    int64_t n = 0;
    for (char c : text) {
        if (c < '0' || c > '9' || n > (std::numeric_limits<int64_t>::max() - (c - '0')) / 10) return false;
        n = n * 10 + (c - '0');
    }
    value = n;
    return true;
}

std::vector<std::string> split(const std::string& line) {
    std::istringstream input(line);
    std::vector<std::string> result;
    for (std::string word; input >> word;) result.push_back(word);
    return result;
}

// Build the entire position first so an invalid command cannot damage the current game.
bool set_position(const std::vector<std::string>& words, Board& board, std::vector<uint64_t>& history) {
    if (words.size() < 2) return false;
    Board next;
    size_t i;
    if (words[1] == "startpos") {
        next = Board::start();
        i = 2;
    } else if (words[1] == "fen" && words.size() >= 8) {
        std::string fen;
        for (size_t n = 2; n < 8; ++n) {
            if (n != 2) fen += ' ';
            fen += words[n];
        }
        if (!Board::from_fen(fen, next)) return false;
        i = 8;
    } else return false;

    std::vector<uint64_t> next_history{next.hash()};
    if (i < words.size()) {
        if (words[i++] != "moves") return false;
        for (; i < words.size(); ++i) {
            auto legal = next.legal_moves();
            auto found = std::find_if(legal.begin(), legal.end(), [&](const Move& move) {
                return move.uci() == words[i];
            });
            if (found == legal.end()) return false;
            next = next.after(*found);
            next_history.push_back(next.hash());
        }
    }
    board = next;
    history = std::move(next_history);
    return true;
}

chess::SearchLimits parse_go(const std::vector<std::string>& words, const Board& board) {
    chess::SearchLimits limits;
    int64_t wtime = -1, btime = -1, winc = 0, binc = 0, movetime = -1, moves_to_go = 30;
    for (size_t i = 1; i < words.size(); ++i) {
        const std::string& key = words[i];
        if (key == "infinite") { limits.infinite = true; continue; }
        if (key == "searchmoves") {
            limits.restrict_moves = true;
            auto legal = board.legal_moves();
            while (i + 1 < words.size()) {
                auto found = std::find_if(legal.begin(), legal.end(), [&](const Move& move) {
                    return move.uci() == words[i + 1];
                });
                if (found == legal.end()) break;
                limits.search_moves.push_back(*found);
                ++i;
            }
            continue;
        }
        if (key != "wtime" && key != "btime" && key != "winc" && key != "binc" &&
            key != "movetime" && key != "movestogo" && key != "depth" && key != "nodes") continue;
        if (i + 1 >= words.size()) break;
        int64_t n;
        if (!number(words[++i], n)) continue;
        if (key == "wtime") wtime = n;
        else if (key == "btime") btime = n;
        else if (key == "winc") winc = n;
        else if (key == "binc") binc = n;
        else if (key == "movetime") movetime = n;
        else if (key == "movestogo") moves_to_go = std::max<int64_t>(1, std::min<int64_t>(n, 1000));
        else if (key == "depth") limits.depth = static_cast<int>(std::min<int64_t>(n, 126));
        else if (key == "nodes") limits.nodes = static_cast<uint64_t>(n);
    }
    // Cap duration before arithmetic and leave a small reserve for the GUI and OS.
    constexpr int64_t MAX_MS = 24 * 60 * 60 * 1000;
    if (movetime >= 0) {
        movetime = std::min(movetime, MAX_MS);
        const int64_t reserve = std::min<int64_t>(30, movetime / 20);
        limits.time_ms = std::max<int64_t>(1, movetime - reserve);
        limits.soft_time_ms = limits.time_ms;
    } else if (!limits.infinite && (board.side == 1 ? wtime : btime) >= 0) {
        const int64_t remaining = std::min(board.side == 1 ? wtime : btime, MAX_MS);
        const int64_t increment = std::min(board.side == 1 ? winc : binc, MAX_MS);
        // The soft budget is the planned time for this move. A deeper last
        // iteration may run to the hard limit, but never past the time reserve.
        const int64_t reserve = std::min<int64_t>(300, std::max<int64_t>(20, remaining / 25));
        const int64_t usable = std::max<int64_t>(1, remaining - reserve);
        const int64_t budget = remaining / moves_to_go + increment * 3 / 4;
        limits.soft_time_ms = std::max<int64_t>(1, std::min(budget, usable));
        limits.time_ms = std::max<int64_t>(1, std::min(usable,
            limits.soft_time_ms + std::max<int64_t>(50, limits.soft_time_ms / 2)));
    }
    return limits;
}

} // namespace

int main() {
    Board board = Board::start();
    std::vector<uint64_t> history{board.hash()};
    chess::Search search;
    const chess::OpeningBook opening_book;
    std::atomic<bool> stop{false};
    std::thread worker;
    auto stop_search = [&] {
        if (worker.joinable()) {
            stop.store(true, std::memory_order_relaxed);
            worker.join();
        }
    };

    for (std::string line; std::getline(std::cin, line);) {
        const auto words = split(line);
        if (words.empty()) continue;
        const std::string& cmd = words[0];
        if (cmd == "uci") {
            output("id name Freebuff Knight");
            output("id author Freebuff");
            output("uciok");
        } else if (cmd == "isready") {
            output("readyok");
        } else if (cmd == "ucinewgame") {
            stop_search();
            board = Board::start();
            history = {board.hash()};
            search.clear();
        } else if (cmd == "position") {
            stop_search();
            if (!set_position(words, board, history)) output("info string Invalid position command");
        } else if (cmd == "go") {
            stop_search();
            chess::SearchLimits limits = parse_go(words, board);
            if (limits.depth == 0 && limits.nodes == 0 && !limits.infinite &&
                !limits.restrict_moves) {
                Move book_move;
                if (opening_book.find(board, book_move)) {
                    output("info string opening book");
                    output("bestmove " + book_move.uci());
                    continue;
                }
            }
            Board current = board;
            std::vector<uint64_t> current_history = history;
            stop.store(false, std::memory_order_relaxed);
            worker = std::thread([&, current, current_history, limits] {
                auto legal = current.legal_moves();
                if (limits.restrict_moves) {
                    legal.erase(std::remove_if(legal.begin(), legal.end(), [&](const Move& move) {
                        return std::find(limits.search_moves.begin(), limits.search_moves.end(), move) == limits.search_moves.end();
                    }), legal.end());
                }
                Move move;
                if (!legal.empty()) {
                    const auto report = [](const std::string& text) { output("info " + text); };
                    move = search.run(current, current_history, limits, stop, report);
                }
                // Infinite search only reports its result when the GUI sends stop.
                while (limits.infinite && !stop.load(std::memory_order_relaxed))
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                output("bestmove " + (legal.empty() ? std::string("0000") : move.uci()));
            });
        } else if (cmd == "stop") {
            stop_search();
        } else if (cmd == "quit") {
            stop_search();
            return 0;
        }
    }
    stop_search();
}
