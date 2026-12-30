#include "replay/replay_worker.hpp"

#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

using namespace std::chrono_literals;

static void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
static void put(std::string& bytes, std::uint64_t value, unsigned width) {
    for (unsigned i = width; i > 0; --i) bytes.push_back(static_cast<char>(value >> ((i - 1) * 8)));
}
static std::string header(char type, std::uint64_t time = 0) {
    std::string p(1, type);
    put(p, type == 'S' ? 0 : 7, 2); put(p, 0, 2); put(p, time, 6);
    return p;
}
static std::string directory() {
    auto p = header('R') + "NVDA    QN";
    put(p, 100, 4); p += "NCABPNN1N"; put(p, 1, 4); p += 'N';
    return p;
}
static std::string add(std::uint64_t id, unsigned quantity, bool attributed = false) {
    auto p = header(attributed ? 'F' : 'A');
    put(p,id,8); p += attributed ? 'S' : 'B'; put(p,quantity,4); p += "NVDA    ";
    put(p,attributed ? 1010000 : 1000000,4);
    if (attributed) p += "TEST";
    return p;
}
static std::string execution(std::uint64_t id, unsigned quantity, std::uint64_t time = 0, bool priced = false) {
    auto p = header(priced ? 'C' : 'E',time);
    put(p,id,8); put(p,quantity,4); put(p,1,8);
    if (priced) { p += 'N'; put(p,1000001,4); }
    return p;
}
static std::string cancel(std::uint64_t id, unsigned quantity) {
    auto p = header('X'); put(p,id,8); put(p,quantity,4); return p;
}
struct Fixture {
    std::filesystem::path path = std::filesystem::current_path() /
        ("worker-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".itch");
    explicit Fixture(const std::vector<std::string>& messages) {
        std::ofstream out(path, std::ios::binary);
        for (const auto& p : messages) {
            const char length[] = {static_cast<char>(p.size() >> 8), static_cast<char>(p.size())};
            out.write(length,2); out.write(p.data(),static_cast<std::streamsize>(p.size()));
        }
        out.put(0); out.put(0);
        check(bool(out), "Could not write worker fixture");
    }
    ~Fixture() { std::error_code error; std::filesystem::remove(path,error); }
};
template <typename Predicate>
static std::shared_ptr<const WorkerSnapshot> wait_for(ReplayWorker& worker, Predicate predicate) {
    const auto end = std::chrono::steady_clock::now() + 5s;
    while (std::chrono::steady_clock::now() < end) {
        auto snapshot = worker.latest();
        if (predicate(*snapshot)) return snapshot;
        std::this_thread::sleep_for(1ms);
    }
    throw std::runtime_error("Worker did not reach expected state before timeout");
}
static void test_lifecycle() {
    auto u = header('U'); put(u,1,8); put(u,3,8); put(u,80,4); put(u,999900,4);
    auto d = header('D'); put(d,2,8);
    Fixture file({directory(),add(1,100),add(2,50,true),execution(1,40),execution(2,10,0,true),
                  cancel(1,10),u,d,execution(3,80),header('P')+std::string(33,0),header('S')+'C'});
    ReplayWorker worker({file.path,0,0,60});
    worker.start();
    auto final = wait_for(worker, [](const auto& s) { return s.state == ReplayState::complete || s.state == ReplayState::error; });
    check(final->state == ReplayState::complete, "Worker lifecycle failed");
    check(final->records == 11 && final->bytes == final->file_bytes && final->skipped == 1, "Worker progress incorrect");
    check(final->applied == std::array<std::uint64_t,7>{1,1,2,1,1,1,1}, "Worker dispatch counts incorrect");
    check(final->book.active_orders == 0 && final->book.stock_locate == 7, "Worker final book incorrect");
}
static void test_pause_and_immutable_publication() {
    Fixture file({directory(),add(1,100),execution(1,100,10000000000ULL),header('S',11000000000ULL)+'C'});
    ReplayWorker worker({file.path,1,0,60});
    worker.start();
    auto saved = wait_for(worker, [](const auto& s) { return s.records == 2 && !s.book.bids.empty(); });
    worker.set_paused(true);
    auto paused = wait_for(worker, [](const auto& s) { return s.state == ReplayState::paused; });
    check(paused->records == 2 && paused->book.bids[0].shares == 100, "Worker published future state while waiting");
    std::this_thread::sleep_for(30ms);
    check(worker.latest()->records == 2, "Paused worker consumed messages");
    worker.set_speed(0);
    worker.set_paused(false);
    auto final = wait_for(worker, [](const auto& s) { return s.state == ReplayState::complete; });
    check(final->book.active_orders == 0 && final->generation > saved->generation, "Resume did not finish");
    check(saved->book.bids[0].shares == 100 && saved->records == 2, "Published snapshot was mutated");
}
static void test_stop_and_errors() {
    Fixture file({directory(),add(1,100),execution(1,100,3600000000000ULL)});
    ReplayWorker worker({file.path,1,0,60,true});
    worker.start();
    wait_for(worker, [](const auto& s) { return s.state == ReplayState::paused; });
    worker.request_stop();
    auto stopped = wait_for(worker, [](const auto& s) { return s.state == ReplayState::stopped; });
    check(stopped->records == 0, "Stop while initially paused consumed a message");

    Fixture bad({directory(),add(1,100),execution(999,1)});
    ReplayWorker invalid({bad.path,0,0,60});
    invalid.start();
    auto failure = wait_for(invalid, [](const auto& s) { return s.state == ReplayState::error; });
    check(failure->records == 2 && failure->book.active_orders == 1, "Rejected update corrupted progress or state");
    check(failure->error.find("record 3") != std::string::npos, "Worker error lacks record number");
    ReplayWorker missing({file.path.string()+".missing",0,0,60});
    missing.start();
    auto no_file = wait_for(missing, [](const auto& s) { return s.state == ReplayState::error; });
    check(no_file->error.find("Cannot open") != std::string::npos, "File-open error was not published");
}
static void test_multiple_consumers() {
    std::vector<std::string> messages{directory(),add(1,20001)};
    for (unsigned i = 0; i < 20000; ++i) messages.push_back(cancel(1,1));
    messages.push_back(header('S')+'C');
    Fixture file(messages);
    ReplayWorker worker({file.path,0,0,60});
    std::atomic<bool> consistent{true};
    worker.start();
    std::vector<std::jthread> readers;
    for (int i = 0; i < 4; ++i) readers.emplace_back([&](std::stop_token stop) {
        std::uint64_t generation = 0;
        while (!stop.stop_requested()) {
            const auto snapshot = worker.latest();
            if (snapshot->generation < generation) consistent = false;
            generation = snapshot->generation;
            if (!snapshot->book.bids.empty() && snapshot->book.bids[0].shares + snapshot->applied[4] != 20001)
                consistent = false;
            if (snapshot->state == ReplayState::complete || snapshot->state == ReplayState::error) break;
            std::this_thread::yield();
        }
    });
    const auto final = wait_for(worker, [](const auto& s) { return s.state == ReplayState::complete; });
    for (auto& reader : readers) { reader.request_stop(); reader.join(); }
    check(consistent && final->book.bids[0].shares == 1, "Consumers observed a torn snapshot");
}
int main(int argc, char** argv) {
    try {
        test_lifecycle(); test_pause_and_immutable_publication(); test_stop_and_errors(); test_multiple_consumers();
        if (argc == 2) {
            ReplayWorker file({argv[1],0,0,10});
            file.start();
            const auto deadline = std::chrono::steady_clock::now() + 5min;
            while (true) {
                const auto snapshot = file.latest();
                if (snapshot->state == ReplayState::error) throw std::runtime_error(snapshot->error);
                if (snapshot->state == ReplayState::complete) {
                    std::cout << "File records: " << snapshot->records << "\nActive orders: " << snapshot->book.active_orders
                              << "\nApplied A/F/E/C/X/D/U:";
                    for (auto count : snapshot->applied) std::cout << ' ' << count;
                    std::cout << '\n';
                    break;
                }
                if (std::chrono::steady_clock::now() >= deadline) throw std::runtime_error("Full-file worker check timed out");
                std::this_thread::sleep_for(100ms);
            }
        } else if (argc > 2) throw std::runtime_error("Usage: replay_worker_tests [uncompressed-file]");
        std::cout << "PASS: producer/consumer publication, replay parity, pause/resume, stop, and errors\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
