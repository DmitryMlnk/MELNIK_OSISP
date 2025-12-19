#include <windows.h>
#include <iostream>
#include <vector>

struct ProcessTask {
    const char* command;   // Command line to execute
    DWORD timeoutMs;       // How long to wait before killing (ms)
};

// Function to start all processes and return their PROCESS_INFORMATION
std::vector<PROCESS_INFORMATION> StartProcesses(const std::vector<ProcessTask>& tasks) {
    std::vector<PROCESS_INFORMATION> processes(tasks.size());

    for (size_t i = 0; i < tasks.size(); ++i) {
        STARTUPINFO si;
        ZeroMemory(&si, sizeof(si));
        si.cb = sizeof(si);
        ZeroMemory(&processes[i], sizeof(PROCESS_INFORMATION));

        std::cout << "[*] Starting process " << (i + 1)
            << " with timeout " << tasks[i].timeoutMs / 1000 << "s\n";

        if (CreateProcess(
            NULL,
            (LPSTR)tasks[i].command,
            NULL,
            NULL,
            FALSE,
            0,
            NULL,
            NULL,
            &si,
            &processes[i]))
        {
            std::cout << "[+] Process " << (i + 1) << " started. PID: "
                << processes[i].dwProcessId << "\n";
        }
        else {
            std::cout << "[X] Failed to start process " << (i + 1)
                << ". Error: " << GetLastError() << "\n";
        }
    }

    return processes;
}

// Function to monitor and close processes
void MonitorProcesses(const std::vector<ProcessTask>& tasks, std::vector<PROCESS_INFORMATION>& processes) {
    for (size_t i = 0; i < processes.size(); ++i) {
        DWORD result = WaitForSingleObject(processes[i].hProcess, tasks[i].timeoutMs);

        if (result == WAIT_TIMEOUT) {
            std::cout << "[!] Process " << (i + 1) << " timed out, terminat-ing...\n";
            TerminateProcess(processes[i].hProcess, 0);
        }
        else {
            std::cout << "[+] Process " << (i + 1) << " exited normally.\n";
        }

        CloseHandle(processes[i].hProcess);
        CloseHandle(processes[i].hThread);
    }
}

int main() {
    std::vector<ProcessTask> tasks = {
        { "notepad.exe",  5000 },
        { "notepad.exe", 10000 },
        { "notepad.exe", 15000 }
    };

    while (true) {
        // Start processes
        std::vector<PROCESS_INFORMATION> processes = StartProcesses(tasks);

        // Monitor and close them
        MonitorProcesses(tasks, processes);

        std::cout << "\n[*] All processes handled. Looping again in 5 sec-onds...\n";
        Sleep(5000);
    }

    return 0;
}