#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <random>
#include <string>

// generator, sorter, stats, printer
// поочерёдно читают и записывают данные в каналы
namespace {

constexpr uint32_t MAGIC = 0x50495045; // 'PIPE'
constexpr uint32_t TYPE_DATA = 1;
constexpr uint32_t TYPE_END  = 2;
constexpr uint32_t MAX_ELEMS = 32;

template <typename T>
constexpr T clamp_val(T v, T lo, T hi) {
    return (v < lo) ? lo : (v > hi) ? hi : v;
}

struct Packet {
    uint32_t magic = MAGIC;
    uint32_t type  = TYPE_DATA;
    uint32_t id    = 0;
    uint32_t count = 0;
    int32_t  data[MAX_ELEMS]{};
    int32_t  minValue = 0;
    int32_t  maxValue = 0;
    int64_t  sum      = 0;
};

std::wstring widen_ascii(const std::string& s) {
    return {s.begin(), s.end()};
}

std::string arg_value(int argc, char** argv, const std::string& key, const std::string& def = {}) {
    for (int i = 1; i + 1 < argc; ++i) {
        if (argv[i] == key) return argv[i + 1];
    }
    return def;
}

bool has_flag(int argc, char** argv, const std::string& flag) {
    for (int i = 1; i < argc; ++i) {
        if (argv[i] == flag) return true;
    }
    return false;
}

int arg_int(int argc, char** argv, const std::string& key, int def) {
    const std::string v = arg_value(argc, argv, key, "");
    if (v.empty()) return def;
    try {
        return std::stoi(v);
    } catch (...) {
        return def;
    }
}

bool write_packet(HANDLE h, const Packet& p) {
    DWORD written = 0;
    const BOOL ok = WriteFile(h, &p, static_cast<DWORD>(sizeof(Packet)), &written, nullptr);
    return ok && written == sizeof(Packet);
}

bool read_packet(HANDLE h, Packet& p) {
    DWORD read = 0;
    const BOOL ok = ReadFile(h, &p, static_cast<DWORD>(sizeof(Packet)), &read, nullptr);
    if (!ok) {
        const DWORD e = GetLastError();
        if (e == ERROR_BROKEN_PIPE || e == ERROR_NO_DATA) return false;
        std::cerr << "ReadFile failed, error=" << e << "\n";
        return false;
    }
    if (read != sizeof(Packet)) {
        std::cerr << "ReadFile: short read " << read << " bytes\n";
        return false;
    }
    return true;
}

HANDLE create_inbound_pipe_and_wait(const std::wstring& pipeName) {
    // Win32 docs: CreateNamedPipe + ConnectNamedPipe (blocking) for server side.
    HANDLE hPipe = CreateNamedPipeW(
        pipeName.c_str(),
        PIPE_ACCESS_INBOUND,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
        1,
        sizeof(Packet),
        sizeof(Packet),
        0,
        nullptr
    );

    if (hPipe == INVALID_HANDLE_VALUE) {
        std::cerr << "CreateNamedPipeW failed, error=" << GetLastError() << "\n";
        return INVALID_HANDLE_VALUE;
    }

    // Wait for client.
    const BOOL connected = ConnectNamedPipe(hPipe, nullptr) ? TRUE : (GetLastError() == ERROR_PIPE_CONNECTED);
    if (!connected) {
        std::cerr << "ConnectNamedPipe failed, error=" << GetLastError() << "\n";
        CloseHandle(hPipe);
        return INVALID_HANDLE_VALUE;
    }

    return hPipe;
}

HANDLE connect_outbound_pipe(const std::wstring& pipeName) {
    // Win32 docs: CreateFile for client end + WaitNamedPipe on ERROR_PIPE_BUSY/when waiting.
    while (true) {
        HANDLE h = CreateFileW(
            pipeName.c_str(),
            GENERIC_WRITE,
            0,
            nullptr,
            OPEN_EXISTING,
            0,
            nullptr
        );

        if (h != INVALID_HANDLE_VALUE) return h;

        const DWORD e = GetLastError();
        if (e == ERROR_PIPE_BUSY) {
            // Wait until an instance becomes available (may still fail; loop covers it).
            WaitNamedPipeW(pipeName.c_str(), 2000);
            continue;
        }
        if (e == ERROR_FILE_NOT_FOUND) {
            // Server not created yet.
            Sleep(200);
            continue;
        }

        std::cerr << "CreateFileW(pipe client) failed, error=" << e << "\n";
        return INVALID_HANDLE_VALUE;
    }
}

std::wstring self_exe_path() {
    std::wstring buf(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, &buf[0], static_cast<DWORD>(buf.size()));
    if (n == 0 || n >= buf.size()) return L"";
    buf.resize(n);
    return buf;
}

bool spawn_process(const std::wstring& exePath, const std::wstring& cmdLine, PROCESS_INFORMATION& pi) {
    STARTUPINFOW si{};
    si.cb = sizeof(si);

    std::wstring mutableCmd = cmdLine; // CreateProcessW требует изменяемую строку
    const BOOL ok = CreateProcessW(
        exePath.c_str(),
        &mutableCmd[0],
        nullptr,
        nullptr,
        FALSE,
        0,
        nullptr,
        nullptr,
        &si,
        &pi
    );

    if (!ok) {
        std::wcerr << L"CreateProcessW failed, error=" << GetLastError() << L"\n";
        return false;
    }
    CloseHandle(pi.hThread);
    return true;
}

int run_generator(const std::wstring& outPipe, int requests, int blockSize) {
    std::cout << "[generator] connecting to " << std::string(outPipe.begin(), outPipe.end()) << "\n";
    HANDLE hOut = connect_outbound_pipe(outPipe);
    if (hOut == INVALID_HANDLE_VALUE) return 2;

    std::mt19937 rng(static_cast<uint32_t>(GetTickCount()));
    std::uniform_int_distribution<int32_t> dist(-1000, 1000);
    std::uniform_int_distribution<int> pause(80, 240);

    blockSize = clamp_val(blockSize, 1, static_cast<int>(MAX_ELEMS));

    for (uint32_t id = 1; id <= static_cast<uint32_t>(requests); ++id) {
        Packet p{};
        p.type  = TYPE_DATA;
        p.id    = id;
        p.count = static_cast<uint32_t>(blockSize);
        for (int i = 0; i < blockSize; ++i) p.data[i] = dist(rng);

        if (!write_packet(hOut, p)) {
            std::cerr << "[generator] WriteFile failed, error=" << GetLastError() << "\n";
            CloseHandle(hOut);
            return 3;
        }

        std::cout << "[generator] sent block id=" << id << " size=" << blockSize << "\n";
        Sleep(pause(rng));
    }

    Packet end{};
    end.type = TYPE_END;
    if (!write_packet(hOut, end)) {
        std::cerr << "[generator] WriteFile(END) failed, error=" << GetLastError() << "\n";
        CloseHandle(hOut);
        return 4;
    }
    std::cout << "[generator] sent END\n";

    CloseHandle(hOut);
    return 0;
}

int run_sorter(const std::wstring& inPipe, const std::wstring& outPipe) {
    std::cout << "[sorter] waiting inbound " << std::string(inPipe.begin(), inPipe.end()) << "\n";
    HANDLE hIn = create_inbound_pipe_and_wait(inPipe);
    if (hIn == INVALID_HANDLE_VALUE) return 2;

    std::cout << "[sorter] connecting outbound " << std::string(outPipe.begin(), outPipe.end()) << "\n";
    HANDLE hOut = connect_outbound_pipe(outPipe);
    if (hOut == INVALID_HANDLE_VALUE) {
        CloseHandle(hIn);
        return 3;
    }

    std::mt19937 rng(static_cast<uint32_t>(GetTickCount() ^ 0xA5A5A5A5));
    std::uniform_int_distribution<int> pause(120, 360);

    Packet p{};
    while (read_packet(hIn, p)) {
        if (p.magic != MAGIC) {
            std::cerr << "[sorter] bad magic, drop packet\n";
            continue;
        }
        if (p.type == TYPE_END) {
            write_packet(hOut, p);
            std::cout << "[sorter] got END, forwarded\n";
            break;
        }

        const uint32_t n = std::min<uint32_t>(p.count, MAX_ELEMS);
        std::sort(p.data, p.data + n);

        if (!write_packet(hOut, p)) {
            std::cerr << "[sorter] WriteFile failed, error=" << GetLastError() << "\n";
            break;
        }

        std::cout << "[sorter] sorted id=" << p.id << "\n";
        Sleep(pause(rng));
    }

    CloseHandle(hIn);
    CloseHandle(hOut);
    return 0;
}

int run_stats(const std::wstring& inPipe, const std::wstring& outPipe) {
    std::cout << "[stats] waiting inbound " << std::string(inPipe.begin(), inPipe.end()) << "\n";
    HANDLE hIn = create_inbound_pipe_and_wait(inPipe);
    if (hIn == INVALID_HANDLE_VALUE) return 2;

    std::cout << "[stats] connecting outbound " << std::string(outPipe.begin(), outPipe.end()) << "\n";
    HANDLE hOut = connect_outbound_pipe(outPipe);
    if (hOut == INVALID_HANDLE_VALUE) {
        CloseHandle(hIn);
        return 3;
    }

    std::mt19937 rng(static_cast<uint32_t>(GetTickCount() ^ 0x5A5A5A5A));
    std::uniform_int_distribution<int> pause(90, 240);

    Packet p{};
    while (read_packet(hIn, p)) {
        if (p.magic != MAGIC) {
            std::cerr << "[stats] bad magic, drop packet\n";
            continue;
        }
        if (p.type == TYPE_END) {
            write_packet(hOut, p);
            std::cout << "[stats] got END, forwarded\n";
            break;
        }

        const uint32_t n = std::min<uint32_t>(p.count, MAX_ELEMS);
        if (n > 0) {
            int32_t mn = p.data[0];
            int32_t mx = p.data[0];
            int64_t sm = 0;
            for (uint32_t i = 0; i < n; ++i) {
                mn = std::min(mn, p.data[i]);
                mx = std::max(mx, p.data[i]);
                sm += p.data[i];
            }
            p.minValue = mn;
            p.maxValue = mx;
            p.sum      = sm;
        }

        if (!write_packet(hOut, p)) {
            std::cerr << "[stats] WriteFile failed, error=" << GetLastError() << "\n";
            break;
        }

        std::cout << "[stats] computed stats id=" << p.id << "\n";
        Sleep(pause(rng));
    }

    CloseHandle(hIn);
    CloseHandle(hOut);
    return 0;
}

int run_printer(const std::wstring& inPipe) {
    std::cout << "[printer] waiting inbound " << std::string(inPipe.begin(), inPipe.end()) << "\n";
    HANDLE hIn = create_inbound_pipe_and_wait(inPipe);
    if (hIn == INVALID_HANDLE_VALUE) return 2;

    Packet p{};
    while (read_packet(hIn, p)) {
        if (p.magic != MAGIC) {
            std::cerr << "[printer] bad magic, drop packet\n";
            continue;
        }
        if (p.type == TYPE_END) {
            std::cout << "[printer] got END, exiting\n";
            break;
        }

        const uint32_t n = std::min<uint32_t>(p.count, MAX_ELEMS);
        const double mean = (n > 0) ? (static_cast<double>(p.sum) / static_cast<double>(n)) : 0.0;

        std::cout << "[printer] id=" << p.id
                  << " n=" << n
                  << " min=" << p.minValue
                  << " max=" << p.maxValue
                  << " mean=" << std::fixed << std::setprecision(2) << mean
                  << " data=[";

        for (uint32_t i = 0; i < n; ++i) {
            if (i) std::cout << ' ';
            std::cout << p.data[i];
        }
        std::cout << "]\n";
    }

    CloseHandle(hIn);
    return 0;
}

int run_master(int requests, int blockSize) {
    const DWORD pid = GetCurrentProcessId();
    const std::wstring pipe12 = L"\\\\.\\pipe\\osisp_pipeline_" + std::to_wstring(pid) + L"_12";
    const std::wstring pipe23 = L"\\\\.\\pipe\\osisp_pipeline_" + std::to_wstring(pid) + L"_23";
    const std::wstring pipe34 = L"\\\\.\\pipe\\osisp_pipeline_" + std::to_wstring(pid) + L"_34";

    const std::wstring exe = self_exe_path();
    if (exe.empty()) {
        std::cerr << "[master] GetModuleFileNameW failed\n";
        return 2;
    }

    // Стартуем в обратном порядке, чтобы серверы (inbound) были готовы:
    // printer (server for pipe34) -> stats (server for pipe23) -> sorter (server for pipe12) -> generator (client).
    PROCESS_INFORMATION piPrinter{};
    PROCESS_INFORMATION piStats{};
    PROCESS_INFORMATION piSorter{};
    PROCESS_INFORMATION piGen{};

    auto quotedExe = std::wstring(L"\"") + exe + L"\"";

    const std::wstring cmdPrinter = quotedExe + L" --role printer --in " + pipe34;
    const std::wstring cmdStats   = quotedExe + L" --role stats --in " + pipe23 + L" --out " + pipe34;
    const std::wstring cmdSorter  = quotedExe + L" --role sorter --in " + pipe12 + L" --out " + pipe23;
    const std::wstring cmdGen     = quotedExe + L" --role generator --out " + pipe12 +
                                L" --count " + std::to_wstring(requests) +
                                L" --block " + std::to_wstring(blockSize);

    std::cout << "[master] pipes:\n";
    std::cout << "  1->2: " << std::string(pipe12.begin(), pipe12.end()) << "\n";
    std::cout << "  2->3: " << std::string(pipe23.begin(), pipe23.end()) << "\n";
    std::cout << "  3->4: " << std::string(pipe34.begin(), pipe34.end()) << "\n";

    if (!spawn_process(exe, cmdPrinter, piPrinter)) return 3;
    if (!spawn_process(exe, cmdStats, piStats)) return 4;
    if (!spawn_process(exe, cmdSorter, piSorter)) return 5;
    if (!spawn_process(exe, cmdGen, piGen)) return 6;

    HANDLE procs[4] = {piPrinter.hProcess, piStats.hProcess, piSorter.hProcess, piGen.hProcess};
    WaitForMultipleObjects(4, procs, TRUE, INFINITE);

    DWORD ecPrinter = 0, ecStats = 0, ecSorter = 0, ecGen = 0;
    GetExitCodeProcess(piPrinter.hProcess, &ecPrinter);
    GetExitCodeProcess(piStats.hProcess, &ecStats);
    GetExitCodeProcess(piSorter.hProcess, &ecSorter);
    GetExitCodeProcess(piGen.hProcess, &ecGen);

    std::cout << "[master] exit codes: "
              << "printer=" << ecPrinter << ", "
              << "stats=" << ecStats << ", "
              << "sorter=" << ecSorter << ", "
              << "generator=" << ecGen << "\n";

    CloseHandle(piPrinter.hProcess);
    CloseHandle(piStats.hProcess);
    CloseHandle(piSorter.hProcess);
    CloseHandle(piGen.hProcess);

    return 0;
}

void print_help() {
    std::cout
        << "OSISP Lab: Pipeline modeling via Win32 Named Pipes\n"
        << "\n"
        << "Help:\n"
        << "  pipeline.exe --help\n"
        << "\n"
        << "Run (master):\n"
        << "  pipeline.exe [--count N] [--block M]\n"
        << "\n"
        << "Internal roles (started automatically by master):\n"
        << "  --role generator --out <pipe> [--count N] [--block M]\n"
        << "  --role sorter    --in <pipe>  --out <pipe>\n"
        << "  --role stats     --in <pipe>  --out <pipe>\n"
        << "  --role printer   --in <pipe>\n";
}

} // namespace

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);

    if (has_flag(argc, argv, "--help") || has_flag(argc, argv, "-h") || has_flag(argc, argv, "/?")) {
        print_help();
        return 0;
    }

    const std::string role = arg_value(argc, argv, "--role", "");

    const std::wstring inPipe  = widen_ascii(arg_value(argc, argv, "--in", ""));
    const std::wstring outPipe = widen_ascii(arg_value(argc, argv, "--out", ""));

    if (role.empty()) {
        const int requests  = clamp_val(arg_int(argc, argv, "--count", 10), 1, 1000);
        const int blockSize = clamp_val(arg_int(argc, argv, "--block", 16), 1, static_cast<int>(MAX_ELEMS));
        return run_master(requests, blockSize);
    }

    if (role == "generator") {
        const int requests  = clamp_val(arg_int(argc, argv, "--count", 10), 1, 1000);
        const int blockSize = clamp_val(arg_int(argc, argv, "--block", 16), 1, static_cast<int>(MAX_ELEMS));
        if (outPipe.empty()) {
            std::cerr << "[generator] missing --out\n";
            return 2;
        }
        return run_generator(outPipe, requests, blockSize);
    }

    if (role == "sorter") {
        if (inPipe.empty() || outPipe.empty()) {
            std::cerr << "[sorter] missing --in/--out\n";
            return 2;
        }
        return run_sorter(inPipe, outPipe);
    }

    if (role == "stats") {
        if (inPipe.empty() || outPipe.empty()) {
            std::cerr << "[stats] missing --in/--out\n";
            return 2;
        }
        return run_stats(inPipe, outPipe);
    }

    if (role == "printer") {
        if (inPipe.empty()) {
            std::cerr << "[printer] missing --in\n";
            return 2;
        }
        return run_printer(inPipe);
    }

    std::cerr << "Unknown --role: " << role << "\n";
    print_help();
    return 2;
}


