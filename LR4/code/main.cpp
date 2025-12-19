#include <windows.h>
#include <iostream>
#include <thread>
#include <vector>
#include <chrono>
#include <string>
#include <atomic>

using clk = std::chrono::high_resolution_clock;

struct Config {
    int readers = 3;
    int writers = 2;
    int read_ms = 200;
    int write_ms = 300;
    int run_seconds = 5;
    int timeout_ms = 50;
    int penalty_ms = 100;
};

static void parse_args(int argc, char** argv, Config &c) {
    for (int i = 1; i < argc; ++i) {
        std::string s = argv[i];
        auto get = [&](int &out){ if (i+1<argc) out = std::stoi(argv[++i]); };
        if (s=="--readers") get(c.readers);
        else if (s=="--writers") get(c.writers);
        else if (s=="--read-ms") get(c.read_ms);
        else if (s=="--write-ms") get(c.write_ms);
        else if (s=="--run-seconds") get(c.run_seconds);
        else if (s=="--timeout-ms") get(c.timeout_ms);
        else if (s=="--penalty-ms") get(c.penalty_ms);
        else if (s=="--help"||s=="-h") {
            std::cout<<"Usage: rw_sim_winapi [--readers N] [--writers N] [--read-ms N] [--write-ms N]\n"
                     <<"       [--run-seconds N] [--timeout-ms N] [--penalty-ms N]\n";
            std::exit(0);
        }
    }
}

static HANDLE hReadTry = nullptr;   // binary semaphore: gate for readers (writer preference)
static HANDLE hResource = nullptr;  // binary semaphore: exclusive access to resource
static CRITICAL_SECTION countLock;  // protect readersCount
static CRITICAL_SECTION statsLock;  // protect double totals

static int readersCount = 0;
static int shared_data = 0;
static std::atomic<bool> running{ true };

static LONG successfulReads = 0, failedReads = 0;
static LONG successfulWrites = 0, failedWrites = 0;
static double totalReadWait = 0.0, totalReadOp = 0.0, totalReadPenalty = 0.0;
static double totalWriteWait = 0.0, totalWriteOp = 0.0, totalWritePenalty = 0.0;

static void add_read_stats(double waitSec, double opSec, double penaltySec, bool success) {
    EnterCriticalSection(&statsLock);
    if (success) successfulReads++; else failedReads++;
    totalReadWait += waitSec;
    totalReadOp  += opSec;
    totalReadPenalty += penaltySec;
    LeaveCriticalSection(&statsLock);
}
static void add_write_stats(double waitSec, double opSec, double penaltySec, bool success) {
    EnterCriticalSection(&statsLock);
    if (success) successfulWrites++; else failedWrites++;
    totalWriteWait += waitSec;
    totalWriteOp  += opSec;
    totalWritePenalty += penaltySec;
    LeaveCriticalSection(&statsLock);
}

void reader_thread(int id, const Config &cfg) {
    while (running.load()) {
        auto t0 = clk::now();
        DWORD wr = WaitForSingleObject(hReadTry, cfg.timeout_ms);
        auto tAfterGate = clk::now();
        double waitGate = std::chrono::duration<double>(tAfterGate - t0).count();

        if (wr != WAIT_OBJECT_0) {
            add_read_stats(0.0, 0.0, cfg.penalty_ms / 1000.0, false);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }

        EnterCriticalSection(&countLock);
        readersCount++;
        if (readersCount == 1) {
            WaitForSingleObject(hResource, INFINITE);
        }
        LeaveCriticalSection(&countLock);

        ReleaseSemaphore(hReadTry, 1, NULL);

        double waitSec = waitGate;
        auto op0 = clk::now();
        std::this_thread::sleep_for(std::chrono::milliseconds(cfg.read_ms));
        int val = shared_data; (void)val;
        auto op1 = clk::now();
        double opSec = std::chrono::duration<double>(op1 - op0).count();

        EnterCriticalSection(&countLock);
        readersCount--;
        if (readersCount == 0) {
            ReleaseSemaphore(hResource, 1, NULL);
        }
        LeaveCriticalSection(&countLock);

        add_read_stats(waitSec, opSec, 0.0, true);

        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
}

void writer_thread(int id, const Config &cfg) {
    while (running.load()) {
        auto t0 = clk::now();
        DWORD wrGate = WaitForSingleObject(hReadTry, cfg.timeout_ms);
        auto tAfterGate = clk::now();
        double waitGate = std::chrono::duration<double>(tAfterGate - t0).count();

        if (wrGate != WAIT_OBJECT_0) {
            add_write_stats(0.0, 0.0, cfg.penalty_ms / 1000.0, false);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }

        DWORD wrRes = WaitForSingleObject(hResource, cfg.timeout_ms);
        if (wrRes != WAIT_OBJECT_0) {
            ReleaseSemaphore(hReadTry, 1, NULL);
            add_write_stats(0.0, 0.0, cfg.penalty_ms / 1000.0, false);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }

        auto tAcq = clk::now();
        double waitSec = std::chrono::duration<double>(tAcq - t0).count();

        auto op0 = clk::now();
        std::this_thread::sleep_for(std::chrono::milliseconds(cfg.write_ms));
        int newv = ++shared_data;
        (void)newv;
        auto op1 = clk::now();
        double opSec = std::chrono::duration<double>(op1 - op0).count();

        ReleaseSemaphore(hResource, 1, NULL);
        ReleaseSemaphore(hReadTry, 1, NULL);

        add_write_stats(waitSec, opSec, 0.0, true);

        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
}

int main(int argc, char** argv) {
    Config cfg;
    parse_args(argc, argv, cfg);

    std::cout << "Config: readers="<<cfg.readers<<" writers="<<cfg.writers
              <<" read_ms="<<cfg.read_ms<<" write_ms="<<cfg.write_ms
              <<" run_s="<<cfg.run_seconds<<" timeout_ms="<<cfg.timeout_ms
              <<" penalty_ms="<<cfg.penalty_ms<<"\n";

    hReadTry = CreateSemaphore(NULL, 1, 1, NULL);
    hResource = CreateSemaphore(NULL, 1, 1, NULL);
    InitializeCriticalSection(&countLock);
    InitializeCriticalSection(&statsLock);

    std::vector<std::thread> th;
    for (int i=0;i<cfg.readers;++i) th.emplace_back(reader_thread, i+1, cfg);
    for (int i=0;i<cfg.writers;++i) th.emplace_back(writer_thread, i+1, cfg);

    std::this_thread::sleep_for(std::chrono::seconds(cfg.run_seconds));
    running = false;

    for (auto &t : th) if (t.joinable()) t.join();

    double runSec = double(cfg.run_seconds);
    std::cout << "\n=== Results ===\n";
    std::cout << "Readers: success=" << successfulReads << " fail=" << failedReads
              << " throughput=" << (successfulReads / runSec) << " ops/sec\n";
    std::cout << "  total wait=" << totalReadWait << " s  total op=" << totalReadOp << " s  total penalty="<< totalReadPenalty << " s\n";

    std::cout << "Writers: success=" << successfulWrites << " fail=" << failedWrites
              << " throughput=" << (successfulWrites / runSec) << " ops/sec\n";
    std::cout << "  total wait=" << totalWriteWait << " s  total op=" << totalWriteOp << " s  total penalty="<< totalWritePenalty << " s\n";

    std::cout << "Final shared_data = " << shared_data << "\n";

    DeleteCriticalSection(&countLock);
    DeleteCriticalSection(&statsLock);
    if (hReadTry) CloseHandle(hReadTry);
    if (hResource) CloseHandle(hResource);

    return 0;
}
