/*
 * GS32Link OpenOCD 后端驱动
 * 启动 gs-openocd.exe 子进程, 通过其 GDB RPC 端口(3356)读写目标内存。
 * 用于 cJTAG(两线: TCK+TMS)模式 —— 内置 gslink 位流只支持标准 4 线 JTAG,
 * cJTAG 需要 FTDI nscan1 模式与 JTAG_SEL 引脚控制, 由 gs-openocd 完成。
 */
#include "gs32link.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

static std::string g_global_error = "no error";
static void (*g_log_sink)(const char*, void*) = nullptr;
static void* g_log_user = nullptr;

static void logInfo(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (g_log_sink) g_log_sink(buf, g_log_user);
}

/* extra JSON 值提取(无 JSON 库), 与 gslink 驱动同款 */
static std::string jsonStr(const char* json, const char* key) {
    if (!json || !key) return {};
    const std::string pat = "\"" + std::string(key) + "\"";
    const char* k = strstr(json, pat.c_str());
    const char* c = k ? strchr(k + pat.size(), ':') : nullptr;
    const char* q1 = c ? strchr(c + 1, '"') : nullptr;
    const char* q2 = q1 ? strchr(q1 + 1, '"') : nullptr;
    if (!q1 || !q2) return {};
    return std::string(q1 + 1, q2);
}
static uint32_t jsonUint(const char* json, const char* key) {
    if (!json || !key) return 0;
    const std::string pat = "\"" + std::string(key) + "\"";
    const char* k = strstr(json, pat.c_str());
    const char* c = k ? strchr(k + pat.size(), ':') : nullptr;
    return c ? (uint32_t)strtoul(c + 1, nullptr, 0) : 0;
}

/* ---- GDB RPC 客户端 ---- */
class GdbClient {
public:
    GdbClient() : sock_(INVALID_SOCKET) {}
    ~GdbClient() { close(); }

    bool connectTo(const char* host, int port, int timeout_ms = 3000) {
        sock_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (sock_ == INVALID_SOCKET) return false;
        DWORD tv = (DWORD)timeout_ms;
        setsockopt(sock_, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof(tv));
        setsockopt(sock_, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tv, sizeof(tv));
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons((u_short)port);
        inet_pton(AF_INET, host, &addr.sin_addr);
        if (::connect(sock_, (sockaddr*)&addr, sizeof(addr)) != 0) {
            close();
            return false;
        }
        return true;
    }

    void close() {
        if (sock_ != INVALID_SOCKET) {
            closesocket(sock_);
            sock_ = INVALID_SOCKET;
        }
    }

    bool isConnected() const { return sock_ != INVALID_SOCKET; }

    /* 丢弃所有挂起数据(连上 gdb 后 OpenOCD 可能先推 stop 通知) */
    void drain(int ms) {
        if (!isConnected()) return;
        DWORD old = 0;
        int len = sizeof(old);
        getsockopt(sock_, SOL_SOCKET, SO_RCVTIMEO, (char*)&old, &len);
        DWORD tv = (DWORD)ms;
        setsockopt(sock_, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof(tv));
        char c;
        while (recv(sock_, &c, 1, 0) > 0) {
            if (c == '+') continue;
            if (c == '-') continue;
            if (c != '$') continue;
            /* 完整读一个包并回 ACK, 否则服务器重传后判定客户端失联 */
            while (recv(sock_, &c, 1, 0) > 0) {
                if (c == '#') {
                    char ck[2];
                    recv(sock_, ck, 2, 0);
                    char ack = '+';
                    send(sock_, &ack, 1, 0);
                    break;
                }
            }
        }
        setsockopt(sock_, SOL_SOCKET, SO_RCVTIMEO, (const char*)&old, sizeof(old));
    }

    std::string lastResp;   /* 最近一次响应(诊断用) */

    /* 发送一个 GDB 包并等待响应; 处理 '+'/'-' 确认与重发 */
    std::string command(const std::string& cmd, int timeout_ms = 5000) {
        if (!isConnected()) return "";
        std::string payload = cmd;
        for (int attempt = 0; attempt < 3; ++attempt) {
            std::string pkt = encode(payload);
            const int sent = send(sock_, pkt.c_str(), (int)pkt.size(), 0);
            if (sent != (int)pkt.size()) {
                logInfo("[openocd] gdb send failed wsa=%d sent=%d/%d\n",
                        WSAGetLastError(), sent, (int)pkt.size());
                return "";
            }
            std::string resp;
            auto deadline = std::chrono::steady_clock::now() +
                            std::chrono::milliseconds(timeout_ms);
            bool got = false;
            while (std::chrono::steady_clock::now() < deadline) {
                char ch;
                int n = recv(sock_, &ch, 1, 0);
                if (n <= 0) break;
                if (ch == '+') continue;              /* ack our packet */
                if (ch == '-') { got = false; break; } /* nack -> resend */
                if (ch == '$') {
                    std::string rx;
                    while (std::chrono::steady_clock::now() < deadline) {
                        char c2;
                        int n2 = recv(sock_, &c2, 1, 0);
                        if (n2 <= 0) break;
                        if (c2 == '#') {
                            char ck[2] = {0, 0};
                            recv(sock_, ck, 2, 0);
                            char ack = '+';
                            send(sock_, &ack, 1, 0);   /* ack response */
                            got = true;
                            resp = unescape(rx);
                            lastResp = resp;
                            return resp;
                        }
                        rx += c2;
                    }
                }
            }
            if (got) return resp;
        }
        return "";
    }

    bool readMem(uint32_t addr, uint8_t* out, uint32_t len) {
        char cmd[64];
        snprintf(cmd, sizeof(cmd), "m%x,%x", addr, len);
        for (int tries = 0; tries < 3; ++tries) {
            const std::string resp = command(cmd);
            if (resp.size() == (size_t)len * 2) {
                for (uint32_t i = 0; i < len; ++i) {
                    char hex[3] = {resp[i * 2], resp[i * 2 + 1], 0};
                    out[i] = (uint8_t)strtoul(hex, nullptr, 16);
                }
                return true;
            }
        }
        return false;
    }

    bool writeMem(uint32_t addr, const uint8_t* data, uint32_t len) {
        char head[64];
        snprintf(head, sizeof(head), "M%x,%x:", addr, len);
        std::string cmd = head;
        for (uint32_t i = 0; i < len; ++i) {
            char hex[3];
            snprintf(hex, sizeof(hex), "%02x", data[i]);
            cmd += hex;
        }
        for (int tries = 0; tries < 3; ++tries)
            if (command(cmd) == "OK") return true;
        return false;
    }

private:
    static std::string encode(const std::string& payload) {
        /* '$' '/'#'/'}'/'*' 需转义(GDB 协议); 我们的命令只含 hex/字母, 一般不用 */
        std::string body;
        for (char c : payload) {
            if (c == '$' || c == '#' || c == '}' || c == '*') {
                body += '}';
                body += (char)(c ^ 0x20);
            } else {
                body += c;
            }
        }
        uint8_t sum = 0;
        for (char c : body) sum += (uint8_t)c;
        char tail[4];
        snprintf(tail, sizeof(tail), "#%02x", sum);
        return "$" + body + tail;
    }
    static std::string unescape(const std::string& s) {
        std::string out;
        out.reserve(s.size());
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '}' && i + 1 < s.size()) {
                out += (char)(s[++i] ^ 0x20);
            } else {
                out += s[i];
            }
        }
        return out;
    }

    SOCKET sock_ = INVALID_SOCKET;
};

/* ---- 状态 ---- */
struct OpenOcdState {
    PROCESS_INFORMATION pi{};
    GdbClient gdb;
    std::mutex mtx;
    std::string err = "no error";
    std::string model;
    bool cjtag = false;
    int gdbPort = 3356;
    /* STREAM */
    std::thread streamThread;
    std::atomic<bool> streaming{false};
    gs32_notify_cb notifyCb = nullptr;
    void* notifyUser = nullptr;
    uint32_t periodNs = 1000000;
    std::vector<gs32_mem_region_t> streamRegions;
    uint64_t seq = 0;
};

static std::string findOpenOcdPath() {
    const char* env = getenv("GS32SCOPE_OPENOCD_PATH");
    if (env && *env) return env;
    const char* paths[] = {
        "C:\\Users\\Jianrong Lin\\Desktop\\GS32Prog\\openocd\\bin\\gs-openocd.exe",
        "C:\\GS32Prog\\openocd\\bin\\gs-openocd.exe",
        ".\\openocd\\bin\\gs-openocd.exe",
    };
    for (const char* p : paths)
        if (GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES) return p;
    return "";
}

static std::string findOpenOcdScripts() {
    const char* env = getenv("GS32SCOPE_OPENOCD_SCRIPTS");
    if (env && *env) return env;
    const char* paths[] = {
        "C:\\Users\\Jianrong Lin\\Desktop\\GS32Prog\\openocd\\scripts",
        "C:\\GS32Prog\\openocd\\scripts",
        ".\\openocd\\scripts",
    };
    for (const char* p : paths)
        if (GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES) return p;
    return "";
}

/* 枚举本机 FTDI 序列号(同目录 FTD2XX.dll): 多台 FT2232H 时必须用
 * -c "set gs32_adapter_serial X" 指定, 否则 OpenOCD 会打开第一台(可能不是目标板) */
typedef int  (*FtCreateInfoList)(unsigned long*);
typedef int  (*FtGetDeviceInfoDetail)(unsigned long, unsigned long*, unsigned long*,
                                      unsigned long*, unsigned long*, void*, void*, void**);

static std::string selfDir() {
    char path[MAX_PATH] = {0};
    GetModuleFileNameA((HMODULE)nullptr, path, MAX_PATH);
    std::string s(path);
    const size_t p = s.find_last_of("\\/");
    return p == std::string::npos ? "." : s.substr(0, p);
}

static std::vector<std::string> listFtdiSerials() {
    std::vector<std::string> out;
    const std::string dll = selfDir() + "\\FTD2XX.dll";
    HMODULE m = LoadLibraryA(dll.c_str());
    if (!m) m = LoadLibraryA("FTD2XX.dll");
    if (!m) return out;
    auto create = (FtCreateInfoList)GetProcAddress(m, "FT_CreateDeviceInfoList");
    auto detail = (FtGetDeviceInfoDetail)GetProcAddress(m, "FT_GetDeviceInfoDetail");
    if (create && detail) {
        unsigned long n = 0;
        if (create(&n) == 0 && n > 0 && n <= 64) {
            for (unsigned long i = 0; i < n; ++i) {
                unsigned long flags = 0, type = 0, id = 0, loc = 0;
                char serial[64] = {0}, desc[128] = {0};
                void* h = nullptr;
                if (detail(i, &flags, &type, &id, &loc, serial, desc, &h) == 0) {
                    if (serial[0]) out.push_back(serial);
                }
            }
        }
    }
    FreeLibrary(m);
    return out;
}

/* 型号 -> DSP 族 cfg(v1.2 / v2.2 / v3.0), 与 GS32Prog 的型号表同族划分 */
static std::string cfgFileForModel(const std::string& m) {
    struct { const char* prefix; const char* cfg; } table[] = {
        {"GS32F0039", "gs32_dsp_v1.2.cfg"},
        {"GS32F0049", "gs32_dsp_v1.2.cfg"},
        {"GS32F0025A", "gs32_dsp_v1.2.cfg"},
        {"GS32FMT5000A", "gs32_dsp_v1.2.cfg"},
        {"GS32FMT5800", "gs32_dsp_v1.2.cfg"},
        {"GS32F37", "gs32_dsp_v2.2_singlecore.cfg"},
        {"GS32F38", "gs32_dsp_v2.2_singlecore.cfg"},
        {"GS32FP65", "gs32_dsp_v2.2_singlecore.cfg"},
    };
    for (const auto& e : table)
        if (m.rfind(e.prefix, 0) == 0) return e.cfg;
    return "gs32_dsp_v3.0.cfg";
}

static void stopProcess(OpenOcdState* s) {
    if (s->pi.hProcess && s->gdb.isConnected()) {
        /* qRcmd "shutdown" = gdb monitor shutdown; 优雅退出会清理 DAP/复位,
         * 直接 TerminateProcess 可能把目标留在坏状态 */
        std::string resp = s->gdb.command("qRcmd,73687574646f776e", 1500);
        logInfo("[openocd] shutdown resp=%s\n", resp.c_str());
        if (WaitForSingleObject(s->pi.hProcess, 2000) == WAIT_OBJECT_0) {
            logInfo("[openocd] exited gracefully\n");
        }
    }
    s->gdb.close();
    if (s->pi.hProcess) {
        TerminateProcess(s->pi.hProcess, 0);
        WaitForSingleObject(s->pi.hProcess, 2000);
        CloseHandle(s->pi.hProcess);
        CloseHandle(s->pi.hThread);
        s->pi.hProcess = nullptr;
        s->pi.hThread = nullptr;
    }
}

static bool startOpenOcd(OpenOcdState* s, const gs32_config_t* cfg) {
    const std::string exe = findOpenOcdPath();
    if (exe.empty()) {
        s->err = "gs-openocd.exe not found (set GS32SCOPE_OPENOCD_PATH)";
        return false;
    }
    const std::string scripts = findOpenOcdScripts();
    if (scripts.empty()) {
        s->err = "OpenOCD scripts not found (set GS32SCOPE_OPENOCD_SCRIPTS)";
        return false;
    }

    const std::string model = jsonStr(cfg->extra, "model");
    const std::string part = jsonStr(cfg->extra, "part_number");
    s->model = part.empty() ? model : part;
    s->cjtag = jsonUint(cfg->extra, "cJTAG") != 0;
    if (s->model.empty()) {
        s->err = "extra JSON missing model";
        return false;
    }
    const uint32_t speed = cfg->speed_khz ? cfg->speed_khz : 4000;
    const std::string cfgFile = cfgFileForModel(s->model);

    /* FTDI 序列号: 环境变量优先; 否则取 FT2232H 通道 A(去掉 D2XX 的尾部
     * 'A' 后缀) —— 与 GS32Prog 端口下拉的 "GJBMR1YZ" 同源. 本机可能插
     * 多台 FTDI 设备(如串口芯片序列号 A/B), 直接取第 0 台会开错设备. */
    std::string serial;
    const char* envSerial = getenv("GS32SCOPE_FTDI_SERIAL");
    if (envSerial && *envSerial) {
        serial = envSerial;
    } else {
        const std::vector<std::string> serials = listFtdiSerials();
        std::string chanB;
        for (size_t i = 0; i < serials.size(); ++i) {
            const std::string& sn = serials[i];
            logInfo("[openocd] FTDI[%zu] serial=%s\n", i, sn.c_str());
            if (sn.size() > 1 && sn.back() == 'A' && serial.empty())
                serial = sn.substr(0, sn.size() - 1);   /* 通道 A 基准序列号 */
            else if (sn.size() > 1 && sn.back() == 'B' && chanB.empty())
                chanB = sn.substr(0, sn.size() - 1);
        }
        if (serial.empty()) serial = chanB;             /* 只有 B 通道也凑合 */
        if (serial.empty() && !serials.empty()) serial = serials[0];
    }
    if (serial.empty()) {
        s->err = "no FTDI device found (check USB/driver)";
        return false;
    }
    logInfo("[openocd] adapter serial: %s\n", serial.c_str());

    std::string cmd = "\"" + exe + "\"";
    cmd += " -s \"" + scripts + "\"";
    cmd += " -c \"set gs32_adapter_speed " + std::to_string(speed) + "\"";
    cmd += " -c \"set gs32_adapter_serial " + serial + "\"";
    cmd += " -c \"set target_power 0\"";
    cmd += " -c \"set gs32_telnet_port disabled\"";
    cmd += " -c \"set gs32_tcl_port disabled\"";
    if (s->cjtag) cmd += " -c \"set cJTAG 1\"";
    cmd += " -c \"set gs32_model " + s->model + "\"";
    cmd += " -c \"set gs32_cfg_mode 1\"";   /* 同 GS32Prog 连接: 带 flash 探测/校验 */
    const char* tmpEnv = getenv("TEMP");
    std::string ocdLog = tmpEnv && *tmpEnv ? tmpEnv : ".";   /* 转正斜杠: OpenOCD 吃反斜杠 */
    for (char& c : ocdLog) if (c == '\\') c = '/';
    if (!ocdLog.empty() && ocdLog.back() != '/') ocdLog += '/';
    ocdLog += "gs32scope_openocd.log";
    cmd += " -l \"" + ocdLog + "\"";
    cmd += " -f \"" + cfgFile + "\"";       /* cfg 内部执行 init resethalt */

    logInfo("[openocd] log file: %s\n", ocdLog.c_str());
    logInfo("[openocd] start: %s\n", cmd.c_str());

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    std::vector<char> cmdline(cmd.begin(), cmd.end());
    cmdline.push_back('\0');
    if (!CreateProcessA(nullptr, cmdline.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, nullptr, &si, &s->pi)) {
        s->err = "CreateProcess failed: " + std::to_string(GetLastError());
        return false;
    }

    /* 等 GDB 端口就绪(init resethalt + flash probe 需数百 ms) */
    for (int i = 0; i < 150; ++i) {
        Sleep(100);
        DWORD exitCode = 0;
        if (GetExitCodeProcess(s->pi.hProcess, &exitCode) && exitCode != STILL_ACTIVE) {
            s->err = "gs-openocd exited, code=" + std::to_string(exitCode) +
                     ", log: " + ocdLog;
            return false;
        }
        if (!s->gdb.connectTo("127.0.0.1", s->gdbPort, 800)) {
            if (i < 3 || (i % 10) == 9)
                logInfo("[openocd] gdb connect try %d failed\n", i);
            continue;
        }
        {
            /* OpenOCD gdb server 会立刻踢掉不说话的客户端: 连上必须先握手 */
            const std::string hs = s->gdb.command("qSupported:multiprocess+", 1500);
            logInfo("[openocd] gdb handshake: %s\n", hs.substr(0, 48).c_str());
            logInfo("[openocd] GDB connected on %d after %d ms\n",
                    s->gdbPort, (i + 1) * 100);
            /* GDB 端口在 examination 后就开放, flash probe/flash init 还没跑完;
             * 等它跑完(约 2s), 进程还活着才算真连上 */
            for (int j = 0; j < 30; ++j) {
                Sleep(100);
                DWORD code = 0;
                if (GetExitCodeProcess(s->pi.hProcess, &code) && code != STILL_ACTIVE) {
                    s->err = "flash init failed, gs-openocd code=" + std::to_string(code) +
                             ", log: " + ocdLog;
                    return false;
                }
            }
            logInfo("[openocd] flash probe OK, target ready\n");
            return true;
        }
    }
    s->err = "GDB port " + std::to_string(s->gdbPort) + " not ready";
    return false;
}

/* ---- ABI ---- */

GS32LINK_EXPORT const char* gs32_driver_name(void) { return "openocd"; }

GS32LINK_EXPORT int gs32_get_version(char* buf, uint32_t buflen) {
    const char* ver = "openocd/1.0";
    const int len = (int)strlen(ver) + 1;
    if (buf && buflen > 0) snprintf(buf, buflen, "%s", ver);
    return len;
}

GS32LINK_EXPORT int gs32_get_caps(gs32_handle_t, uint32_t* caps) {
    if (!caps) return GS32_ERR_PARAM;
    *caps = GS32_CAP_POLL | GS32_CAP_WRITE;
    return GS32_OK;
}

GS32LINK_EXPORT int gs32_open(const gs32_config_t* cfg, gs32_handle_t* out) {
    if (!cfg || !out) return GS32_ERR_PARAM;
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);

    OpenOcdState* s = new OpenOcdState();
    if (!startOpenOcd(s, cfg)) {
        g_global_error = s->err;
        logInfo("[openocd] open failed: %s\n", s->err.c_str());
        stopProcess(s);
        delete s;
        WSACleanup();
        return GS32_ERR_CONNECT;
    }
    *out = s;
    logInfo("[openocd] ready, model=%s cJTAG=%d\n",
            s->model.c_str(), s->cjtag ? 1 : 0);
    return GS32_OK;
}

GS32LINK_EXPORT int gs32_close(gs32_handle_t h) {
    if (!h) return GS32_ERR_PARAM;
    OpenOcdState* s = (OpenOcdState*)h;
    s->streaming = false;
    if (s->streamThread.joinable()) s->streamThread.join();
    stopProcess(s);
    delete s;
    WSACleanup();
    return GS32_OK;
}

GS32LINK_EXPORT int gs32_read(gs32_handle_t h,
                              const gs32_mem_region_t* regions, uint32_t count,
                              uint8_t* out_buf, uint32_t buf_size,
                              uint32_t /*timeout_ms*/) {
    if (!h || !regions || !out_buf) return GS32_ERR_PARAM;
    OpenOcdState* s = (OpenOcdState*)h;
    std::lock_guard<std::mutex> lock(s->mtx);
    uint32_t offset = 0;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t addr = regions[i].addr;
        uint32_t remain = regions[i].size;
        if (offset + remain > buf_size) return GS32_ERR_PARAM;
        uint8_t* dst = out_buf + offset;
        while (remain > 0) {
            /* GDB m 包一次 256 字节稳定 */
            uint32_t chunk = remain > 256 ? 256 : remain;
            if (!s->gdb.readMem(addr, dst, chunk)) {
                std::string r = s->gdb.lastResp.substr(0, 40);
                s->err = "GDB readMem failed @0x" + std::to_string(addr) +
                         " len=" + std::to_string(chunk) + " resp=" + r;
                return GS32_ERR_READ;
            }
            addr += chunk;
            dst += chunk;
            remain -= chunk;
        }
        offset += regions[i].size;
    }
    return GS32_OK;
}

GS32LINK_EXPORT int gs32_write(gs32_handle_t h,
                               const gs32_mem_region_t* regions, uint32_t count,
                               const uint8_t* in_buf, uint32_t buf_size,
                               uint32_t /*timeout_ms*/) {
    if (!h || !regions || !in_buf) return GS32_ERR_PARAM;
    OpenOcdState* s = (OpenOcdState*)h;
    std::lock_guard<std::mutex> lock(s->mtx);
    uint32_t offset = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t addr = regions[i].addr;
        const uint32_t size = regions[i].size;
        if (offset + size > buf_size) return GS32_ERR_PARAM;
        if (!s->gdb.writeMem(addr, in_buf + offset, size)) {
            s->err = "GDB writeMem failed @0x" + std::to_string(addr);
            return GS32_ERR_WRITE;
        }
        offset += size;
    }
    return GS32_OK;
}

GS32LINK_EXPORT const char* gs32_last_error(gs32_handle_t h) {
    if (h) return ((OpenOcdState*)h)->err.c_str();
    return g_global_error.c_str();
}

GS32LINK_EXPORT int gs32_last_write_ms(gs32_handle_t, double* out_ms) {
    if (out_ms) *out_ms = -1;
    return GS32_ERR_NOT_IMPL;
}

/* ---- STREAM: 轮询线程 ---- */
static void streamLoop(OpenOcdState* s) {
    uint32_t total = 0;
    for (const auto& r : s->streamRegions) total += r.size;
    std::vector<uint8_t> buf(total);
    auto next = std::chrono::steady_clock::now();
    while (s->streaming) {
        auto now = std::chrono::steady_clock::now();
        if (now < next) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        next = now + std::chrono::nanoseconds(s->periodNs);

        std::lock_guard<std::mutex> lock(s->mtx);
        bool ok = true;
        uint32_t off = 0;
        for (const auto& r : s->streamRegions) {
            uint32_t addr = r.addr, remain = r.size;
            uint8_t* dst = buf.data() + off;
            while (remain > 0) {
                uint32_t chunk = remain > 256 ? 256 : remain;
                if (!s->gdb.readMem(addr, dst, chunk)) { ok = false; break; }
                addr += chunk;
                dst += chunk;
                remain -= chunk;
            }
            off += r.size;
            if (!ok) break;
        }
        if (!ok || !s->notifyCb) continue;

        gs32_block_hdr_t hdr{};
        hdr.magic = GS32_BLOCK_MAGIC;
        hdr.version = GS32_BLOCK_VERSION;
        hdr.header_size = sizeof(hdr);
        hdr.seq = s->seq++;
        hdr.t0_ns = (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(
            now.time_since_epoch()).count();
        hdr.period_ns = s->periodNs;
        hdr.sample_count = 1;
        hdr.region_count = (uint16_t)s->streamRegions.size();
        hdr.payload_size = total;
        s->notifyCb((gs32_handle_t)s, &hdr, buf.data(), s->notifyUser);
    }
}

GS32LINK_EXPORT int gs32_config_stream(gs32_handle_t h, uint32_t period_ns,
                                       const gs32_mem_region_t* regions, uint32_t count,
                                       const gs32_flush_policy_t*) {
    if (!h || !regions || count == 0) return GS32_ERR_PARAM;
    OpenOcdState* s = (OpenOcdState*)h;
    s->periodNs = period_ns ? period_ns : 1000000;
    s->streamRegions.assign(regions, regions + count);
    return GS32_OK;
}

GS32LINK_EXPORT int gs32_register_notify(gs32_handle_t h, gs32_notify_cb cb, void* user) {
    if (!h) return GS32_ERR_PARAM;
    OpenOcdState* s = (OpenOcdState*)h;
    s->notifyCb = cb;
    s->notifyUser = user;
    return GS32_OK;
}

GS32LINK_EXPORT int gs32_start_stream(gs32_handle_t h) {
    if (!h) return GS32_ERR_PARAM;
    OpenOcdState* s = (OpenOcdState*)h;
    if (s->streaming) return GS32_ERR_STATE;
    s->streaming = true;
    s->streamThread = std::thread(streamLoop, s);
    return GS32_OK;
}

GS32LINK_EXPORT int gs32_stop_stream(gs32_handle_t h) {
    if (!h) return GS32_ERR_PARAM;
    OpenOcdState* s = (OpenOcdState*)h;
    s->streaming = false;
    if (s->streamThread.joinable()) s->streamThread.join();
    return GS32_OK;
}

extern "C" GS32LINK_EXPORT int gs32_set_log_sink(void (*sink)(const char*, void*), void* user) {
    g_log_sink = sink;
    g_log_user = user;
    return GS32_OK;
}
