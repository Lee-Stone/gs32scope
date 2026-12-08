/*
 * 层3: gs32link C ABI 对外接口(gs32link_gslink.dll 入口)
 *
 * 分层架构:
 *   层1 ftdi_jtag   — FTDI(FT2232H) D2XX/MPSSE 直驱, JTAG TAP 状态机
 *   层2 riscv_debug — RISC-V Debug 0.13.2 DTM/DMI/DM/SBA, 提供内存读写
 *   层3 本文件      — gs32_* C ABI(句柄/锁/诊断编排)
 */
#include "gslink_log.h"
#include "riscv_debug.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>

namespace {

using gs32::ErrorState;
using gs32::FtdiJtag;
using gs32::RiscvDebug;

struct GsLinkState {
    ErrorState err;
    std::mutex mtx;
    FtdiJtag jtag;
    RiscvDebug dbg;
    bool sbaDiagDone = false;   /* SBA/Abstract 路径探测只做一次 */
    GsLinkState() : dbg(jtag, err) {}
};

std::string g_global_error = "no error";

/* extra JSON 值提取(无 JSON 库): {"model":"GS32F0039A","idcode":2717717613} */
std::string jsonStr(const char* json, const char* key) {
    if (!json || !key) return {};
    const std::string pat = "\"" + std::string(key) + "\"";
    const char* k = strstr(json, pat.c_str());
    const char* c = k ? strchr(k + pat.size(), ':') : nullptr;
    const char* q1 = c ? strchr(c + 1, '"') : nullptr;
    const char* q2 = q1 ? strchr(q1 + 1, '"') : nullptr;
    if (!q1 || !q2) return {};
    return std::string(q1 + 1, q2);
}

/* extra JSON 无符号整数值; 支持十进制/0x 前缀 */
uint32_t jsonUint(const char* json, const char* key) {
    if (!json || !key) return 0;
    const std::string pat = "\"" + std::string(key) + "\"";
    const char* k = strstr(json, pat.c_str());
    const char* c = k ? strchr(k + pat.size(), ':') : nullptr;
    return c ? (uint32_t)strtoul(c + 1, nullptr, 0) : 0;
}


/* GS32Prog(GS-DSP OpenOCD) 的型号表, 从 gs-openocd.exe 的 gs32_model.c 数据
 * (组表 .data 0x140338560 + 条目数组 .rdata) 逐字节提取:
 *   组0 dsp100_typea(v1.2) / 组1 dsp300_typea(v2.2) /
 *   组2 dsp300_typeb       / 组3 dsp100_typeb(v3.0)
 * 字段即 OpenOCD gs32_get_and_check_model_node 的逐条匹配条件:
 *   seq==/core==/freq>=minFreq/spec==/temp==/target==/flash==/ram==
 * OTP 部件号区 = 0x1FFF4070 起 128 字节(实测+反汇编核实):
 *   +0x55: bit3..0=Temp, bit7..4=Target
 *   +0x60: bit3..0=SPECGrade, bit7..4=RAM 高半字节; +0x61: RAM 低半字节
 *   +0x62: Flash 档;  +0x63: SYS_Freq(小端16);  +0x66: CORE_Type;
 *   +0x67: DEV_Seq(小端16, 00137H 板实测 0xC137)
 * 所选型号与 OTP 实测型号不在同一个 dsp 组 == GS32Prog 在 flash bank 阶段的
 * "expect:GS32F0039 dsp100_typeb, not support" / "flash algorithm is for dsp
 * v1.2, but the target is dsp dsp100_typeb, not match" —— 连接直接失败. */
struct GsModelEntry {
    const char* name;
    uint16_t seq;        /* DEV_Seq */
    uint8_t  core;
    uint16_t minFreq;    /* SYS_Freq 下限(MHz) */
    uint8_t  spec, temp, target, flash;
    uint16_t ram;        /* KiB */
    uint8_t  grp;        /* 所属 dsp 组(0..3) */
};
static const GsModelEntry kGsModels[] = {
    {"GS32F0039", 0x0039, 0, 240, 1, 1, 1, 5, 416, 0},
    {"GS32F0039H", 0x0039, 0, 300, 2, 1, 1, 5, 416, 0},
    {"GS32F0039H1", 0x0039, 0, 240, 2, 1, 1, 5, 416, 0},
    {"GS32F0039P", 0x0039, 0, 240, 3, 1, 1, 6, 416, 0},
    {"GS32F0049", 0x0049, 0, 200, 1, 1, 1, 4, 416, 0},
    {"GS32F0049H", 0x0049, 0, 240, 2, 1, 1, 5, 416, 0},
    {"GS32F0049H1", 0x0049, 0, 200, 2, 1, 1, 5, 416, 0},
    {"GS32FMT5800", 0x5800, 0, 400, 1, 1, 1, 6, 416, 0},
    {"GS32FMT5000A", 0x5000, 0, 320, 1, 1, 1, 4, 200, 0},
    {"GS32F0025A", 0x0025, 0, 160, 1, 1, 1, 2, 200, 0},
    {"GS32F0039-Q", 0x0039, 0, 240, 1, 2, 0, 5, 416, 0},
    {"GS32F0039H-Q", 0x0039, 0, 240, 2, 2, 0, 6, 416, 0},
    {"GS32F0038-Q", 0x0038, 0, 240, 1, 2, 0, 4, 416, 0},
    {"GS32F075", 0xF075, 0, 240, 1, 1, 1, 6, 512, 1},
    {"GS32F075D", 0xF075, 1, 160, 1, 1, 1, 6, 896, 1},
    {"GS32F379S", 0xF379, 0, 300, 1, 1, 1, 8, 512, 1},
    {"GS32F379SX", 0xF379, 0, 300, 1, 1, 1, 8, 512, 1},
    {"GS32F377S", 0xF377, 0, 300, 1, 1, 1, 8, 512, 1},
    {"GS32F377SX", 0xF377, 0, 300, 1, 1, 1, 8, 512, 1},
    {"GS32F374S", 0xF374, 0, 300, 1, 1, 1, 6, 512, 1},
    {"GS32F374SX", 0xF374, 0, 300, 1, 1, 1, 6, 512, 1},
    {"GS32F379SH", 0xF379, 0, 400, 2, 1, 1, 8, 512, 1},
    {"GS32F377SH", 0xF377, 0, 400, 2, 1, 1, 8, 512, 1},
    {"GS32F374SH", 0xF374, 0, 400, 2, 1, 1, 6, 512, 1},
    {"GS32F379SH1", 0xF379, 0, 300, 2, 1, 1, 8, 512, 1},
    {"GS32F377SH1", 0xF377, 0, 300, 2, 1, 1, 8, 512, 1},
    {"GS32F374SH1", 0xF374, 0, 300, 2, 1, 1, 6, 512, 1},
    {"GS32F379D", 0xF379, 1, 300, 1, 1, 1, 8, 896, 1},
    {"GS32F379DX", 0xF379, 1, 300, 1, 1, 1, 8, 896, 1},
    {"GS32F379DY", 0xC379, 1, 300, 1, 1, 1, 8, 896, 1},
    {"GS32F377D", 0xF377, 1, 300, 1, 1, 1, 8, 896, 1},
    {"GS32F377DX", 0xF377, 1, 300, 1, 1, 1, 8, 896, 1},
    {"GS32F374D", 0xF374, 1, 300, 1, 1, 1, 6, 896, 1},
    {"GS32F374DX", 0xF374, 1, 300, 1, 1, 1, 6, 896, 1},
    {"GS32F379DH", 0xF379, 1, 400, 2, 1, 1, 8, 896, 1},
    {"GS32F377DH", 0xF377, 1, 400, 2, 1, 1, 8, 896, 1},
    {"GS32F374DH", 0xF374, 1, 400, 2, 1, 1, 6, 896, 1},
    {"GS32F379DH1", 0xF379, 1, 300, 2, 1, 1, 8, 896, 1},
    {"GS32F377DH1", 0xF377, 1, 300, 2, 1, 1, 8, 896, 1},
    {"GS32F374DH1", 0xF374, 1, 300, 2, 1, 1, 6, 896, 1},
    {"GS32FP65SK", 0xD650, 0, 300, 1, 1, 1, 8, 512, 1},
    {"GS32FP65SKX", 0xD650, 0, 300, 1, 1, 1, 8, 512, 1},
    {"GS32FP65SKH", 0xD650, 0, 400, 2, 1, 1, 8, 512, 1},
    {"GS32FP65SKH1", 0xD650, 0, 300, 2, 1, 1, 8, 512, 1},
    {"GS32FP65DK", 0xD650, 1, 300, 1, 1, 1, 8, 896, 1},
    {"GS32FP65DKX", 0xD650, 1, 300, 1, 1, 1, 8, 896, 1},
    {"GS32FP65DKH", 0xD650, 1, 400, 2, 1, 1, 8, 896, 1},
    {"GS32FP65DKH1", 0xD650, 1, 300, 2, 1, 1, 8, 896, 1},
    {"GS32F388DA", 0xF388, 1, 300, 1, 1, 1, 8, 896, 1},
    {"GS32F388SX", 0xF388, 0, 300, 1, 1, 1, 8, 512, 1},
    {"GS32F379SA", 0xF379, 0, 300, 1, 1, 1, 8, 576, 2},
    {"GS32F377SA", 0xF377, 0, 300, 1, 1, 1, 8, 576, 2},
    {"GS32F374SA", 0xF374, 0, 300, 1, 1, 1, 6, 576, 2},
    {"GS32F379SHA", 0xF379, 0, 400, 1, 1, 1, 8, 576, 2},
    {"GS32F377SHA", 0xF377, 0, 400, 1, 1, 1, 8, 576, 2},
    {"GS32F374SHA", 0xF374, 0, 400, 1, 1, 1, 6, 576, 2},
    {"GS32F379DA", 0xF379, 0, 300, 1, 1, 1, 8, 576, 2},
    {"GS32F377DA", 0xF377, 0, 300, 1, 1, 1, 8, 576, 2},
    {"GS32F374DA", 0xF374, 0, 300, 1, 1, 1, 6, 576, 2},
    {"GS32F379DHA", 0xF379, 1, 400, 1, 1, 1, 8, 1024, 2},
    {"GS32F377DHA", 0xF377, 1, 400, 1, 1, 1, 8, 1024, 2},
    {"GS32F374DHA", 0xF374, 1, 400, 1, 1, 1, 6, 1024, 2},
    {"GS32F388S", 0xF379, 1, 300, 1, 1, 1, 8, 1024, 2},
    {"GS32F388SH", 0xF377, 1, 300, 1, 1, 1, 8, 1024, 2},
    {"GS32F388D", 0xF374, 1, 300, 1, 1, 1, 6, 1024, 2},
    {"GS32F388DH", 0xF379, 1, 400, 1, 1, 1, 8, 1024, 2},
    {"GS32FP65SKE", 0xF377, 1, 400, 1, 1, 1, 8, 1024, 2},
    {"GS32FP65SKEH", 0xF374, 1, 400, 1, 1, 1, 6, 1024, 2},
    {"GS32FP65DKE", 0xF388, 0, 300, 1, 1, 1, 8, 576, 2},
    {"GS32FP65DKEH", 0xF388, 0, 400, 1, 1, 1, 8, 576, 2},
    {"GS32MT8800", 0xF388, 0, 400, 1, 1, 1, 8, 576, 2},
    {"GS32MT8600", 0xF388, 0, 400, 1, 1, 1, 8, 576, 2},
    {"GS32MT8500", 0xF388, 0, 400, 1, 1, 1, 8, 576, 2},
    {"GS32MT8300", 0xF388, 0, 300, 1, 1, 1, 8, 576, 2},
    {"GS32MT7800", 0xF388, 0, 400, 1, 1, 1, 8, 576, 2},
    {"GS32MT7600", 0xF388, 0, 400, 1, 1, 1, 8, 576, 2},
    {"GS32MT7500", 0xF388, 0, 400, 1, 1, 1, 8, 576, 2},
    {"GS32MT7300", 0xF388, 0, 400, 1, 1, 1, 8, 576, 2},
    {"GS32F0025", 0x0025, 0, 160, 1, 1, 1, 2, 200, 3},
    {"GS32F0025H", 0x0025, 0, 240, 2, 1, 1, 4, 200, 3},
    {"GS32F00157", 0xC157, 0, 180, 1, 1, 1, 4, 200, 3},
    {"GS32F00157H", 0xC157, 0, 240, 2, 1, 1, 4, 200, 3},
    {"GS32F00137", 0xC137, 0, 180, 1, 1, 1, 3, 200, 3},
    {"GS32F00137H", 0xC137, 0, 240, 2, 1, 1, 4, 200, 3},
    {"GS32F035", 0xF035, 0, 180, 1, 1, 1, 2, 120, 3},
    {"GS32F035H", 0xF035, 0, 180, 2, 1, 1, 2, 120, 3},
    {"GS32F035P", 0xF035, 0, 240, 3, 1, 1, 4, 200, 3},
    {"GS32F0039A", 0x0039, 0, 240, 1, 1, 1, 4, 200, 3},
    {"GS32F0049A", 0x0049, 0, 240, 1, 1, 1, 4, 200, 3},
    {"GS32FP55A", 0xD550, 0, 300, 1, 1, 1, 4, 200, 3},
    {"GS32FMT5000", 0x5000, 0, 400, 1, 1, 1, 4, 200, 3},
    {"GS32FMT4000", 0x4000, 0, 160, 1, 1, 1, 4, 200, 3},
    {"GS32F00157-Q", 0xC157, 0, 180, 1, 2, 0, 4, 200, 3},
    {"GS32FPW3600", 0x3600, 0, 240, 1, 1, 1, 4, 200, 3},
    {"GS32FPW3300", 0x3300, 0, 120, 1, 1, 1, 4, 200, 3},
};
static const char* kGsGroupNames[4] = {
    "dsp100_typea(v1.2)", "dsp300_typea(v2.2)",
    "dsp300_typeb", "dsp100_typeb(v3.0)",
};

} // namespace

extern "C" {

GS32LINK_EXPORT const char* gs32_driver_name(void) { return "gslink"; }

/* 宿主注册日志回调: 驱动日志(GUI 日志面板)替代控制台弹窗 */
GS32LINK_EXPORT void gs32_set_log_sink(void (*fn)(const char*, void*), void* user) {
    gs32::setLogSink(fn, user);
}

/* 枚举 FTDI 端口描述, '|' 分隔写入 buf; buf=NULL 返回所需字节数 */
GS32LINK_EXPORT int gs32_list_ports(char* buf, uint32_t buflen) {
    gs32::FtdiJtag j;
    std::vector<std::string> ports;
    if (!j.listPorts(ports) || ports.empty()) return 0;
    std::string all;
    for (const auto& p : ports) all += p + "|";
    if (!buf) return (int)all.size() + 1;
    const uint32_t n = buflen < (uint32_t)all.size() + 1 ? buflen
                                                        : (uint32_t)all.size() + 1;
    memcpy(buf, all.c_str(), n);
    return (int)ports.size();
}

GS32LINK_EXPORT int gs32_get_version(char* buf, uint32_t buflen) {
    static const char* v = "gs32link gslink 0.5.0 (D2XX, layered+batch)";
    if (!buf) return (int)strlen(v) + 1;
    uint32_t n = buflen < (uint32_t)strlen(v) + 1 ? buflen : (uint32_t)strlen(v) + 1;
    memcpy(buf, v, n);
    return (int)n;
}

GS32LINK_EXPORT int gs32_get_caps(gs32_handle_t h, uint32_t* caps) {
    if (!caps) return GS32_ERR_PARAM;
    (void)h;
    *caps = GS32_CAP_POLL | GS32_CAP_WRITE;
    return GS32_OK;
}

GS32LINK_EXPORT int gs32_open(const gs32_config_t* cfg, gs32_handle_t* out) {
    if (!cfg || !out) return GS32_ERR_PARAM;
    gs32::debugInit();
    gs32::logInfo("[open] device=%s interface=%s speed=%u\n",
        cfg->device ? cfg->device : "?", cfg->interface ? cfg->interface : "?",
        cfg->speed_khz);
    auto* s = new GsLinkState();
    std::string err;
    /* extra JSON {"port":"desc"}: 指定打开的 FTDI 端口(无 JSON 库, 手工提取) */
    const char* port = nullptr;
    std::string portStr;
    if (cfg->extra) {
        const char* k = strstr(cfg->extra, "\"port\"");
        const char* q1 = k ? strchr(k + 6, '"') : nullptr;
        const char* q2 = q1 ? strchr(q1 + 1, '"') : nullptr;
        if (q1 && q2 && q2 > q1 + 1) {
            portStr.assign(q1 + 1, q2);
            port = portStr.c_str();
        }
    }
    const uint32_t speed = cfg->speed_khz ? cfg->speed_khz : 4000;
    if (!s->jtag.open(speed, port, err)) {
        /* D2XX 打不开(设备被绑到 WinUSB/Nuclei "Hbird FTDI Driver" 等驱动
         * 时 D2XX 列表里没有这块板): 改用 libftdi+libusb 直接按 VID/PID 打开 */
        std::string e2;
        gs32::logInfo("[open] D2XX open failed (%s), trying libftdi/libusb\n", err.c_str());
        if (!s->jtag.openLibusb(speed, port, e2)) {
            g_global_error = err + " / " + e2;
            gs32::logInfo("[open] %s\n", g_global_error.c_str());
            delete s;
            return GS32_ERR_CONNECT;
        }
        gs32::logInfo("[open] using libftdi/libusb backend\n");
    }

    /* 目标校验: 型号 + 期望 IDCODE 来自宿主 extra JSON */
    std::string model;
    uint32_t expectedId = 0, taps = 1, tapIndex = 0;
    if (cfg->extra) {
        model = jsonStr(cfg->extra, "model");
        expectedId = jsonUint(cfg->extra, "idcode");
        taps = jsonUint(cfg->extra, "taps");
        tapIndex = jsonUint(cfg->extra, "tap");
        if (taps == 0) taps = 1;
    }
    if (expectedId) {
        gs32::logInfo("[open] target=%s expected IDCODE=0x%08X chain=%u/%u\n",
                      model.c_str(), expectedId, taps, tapIndex);
    }
    s->jtag.setChain((int)taps, (int)tapIndex);
    s->dbg.setExpectedChip(expectedId, model.c_str());

    /* 连接即完成 TAP/DM 初始化并校验目标; 失败则连接失败 */
    int initRc = s->dbg.ensureReady();
    if (initRc != GS32_OK && !s->jtag.usingLibusb()) {
        /* D2XX 可能开到了另一台 FTDI 设备(本机插了多个 FTDI 时就是这种情况):
         * 关掉, 用 libftdi 直连 0x0403:0x6010 再试一次. */
        std::string e2;
        gs32::logInfo("[open] D2XX 连接失败, 改用 libftdi/libusb 重试\n");
        s->jtag.close();
        if (s->jtag.openLibusb(speed, port, e2)) {
            initRc = s->dbg.ensureReady();
        } else {
            gs32::logInfo("[open] libftdi fallback failed: %s\n", e2.c_str());
        }
    }
    if (initRc != GS32_OK) {
        g_global_error = s->err.text();
        gs32::logInfo("[open] %s\n", g_global_error.c_str());
        s->jtag.close();
        delete s;
        return initRc;
    }
    /* ---- 型号族校验: 复刻 GS32Prog(OpenOCD gs32.c) 的硬件 DSP 族探测 ----
     * eflash_gs32_init 判定 "the target is dsp dsp100_typeb" 的流程(反汇编 0x1400cdde0):
     *   1) JTAG IDCODE 选组: 组表(.data 0x140338560) 每组带 match_idcode:
     *        0x1030AA6D -> dsp100(typea/typeb), 0x10900A6D -> dsp300_typea(v2.2),
     *        0x60900A6D -> dsp300_typeb
     *   2) dsp100 两组(typea 在前/typeb 在后)再读 probe_addr(0x1FFF4070) 的 4 字节:
     *        == 0x84215A5A -> dsp100_typeb(v3.0); 否则 -> dsp100_typea(v1.2)
     *      (trace 中恰好两次 0x1FFF4070 读取即 typea/typeb 各探一次)
     *   3) 所选型号的组 != 探测到的组 -> "flash algorithm is for dsp vX.X, but the
     *      target is dsp YYY, not match" -> flash init 失败 -> 连接失败.
     * 这与 DEV_Seq 无关, OTP 未烧写(0xFFFF)的板子也能判族. */
    {
        const std::string sel = jsonStr(cfg->extra, "part_number");
        const uint32_t idc = s->dbg.detectedIdcode();
        int detGrp = -1;   /* 探测到的 dsp 组: 0=dsp100_typea 1=dsp300_typea 2=dsp300_typeb 3=dsp100_typeb */
        if (idc == 0x10900A6Du) {
            detGrp = 1;
        } else if (idc == 0x60900A6Du) {
            detGrp = 2;
        } else if (idc == 0x1030AA6Du) {
            uint8_t auth[4] = {0};
            if (s->dbg.readMem(0x1FFF4070u, auth, sizeof(auth)) == GS32_OK) {
                const uint32_t v = uint32_t(auth[0]) | (uint32_t(auth[1]) << 8) |
                                   (uint32_t(auth[2]) << 16) | (uint32_t(auth[3]) << 24);
                detGrp = (v == 0x84215A5Au) ? 3 : 0;
            } else {
gs32::logInfo("[open] auth word(0x1FFF4070) read failed, 型号族校验跳过, idc=0x%08X\n", unsigned(idc));
            }
        }
        int selGrp = -1;
        for (const GsModelEntry& m : kGsModels)
            if (sel == m.name) { selGrp = m.grp; break; }
        if (detGrp >= 0) {
            gs32::logInfo("[open] 目标 DSP 族探测: IDCODE=0x%08X -> %s\n",
                          unsigned(idc), kGsGroupNames[detGrp]);
            if (selGrp >= 0 && selGrp != detGrp) {
                g_global_error = std::string("目标不匹配: flash 算法为 ") + kGsGroupNames[selGrp] +
                    ", 但目标是 dsp " + kGsGroupNames[detGrp] +
                    ", not match —— 请改选 " + kGsGroupNames[detGrp] + " 族的型号";
                gs32::logInfo("[open] %s\n", g_global_error.c_str());
                s->jtag.close();
                delete s;
                return GS32_ERR_CONNECT;
            }
            if (selGrp >= 0)
                gs32::logInfo("[open] 型号族匹配: 选择 %s (%s 族)\n",
                              sel.c_str(), kGsGroupNames[selGrp]);
        }
    }
    /* ---- partnumber 校验: 复刻 GS32Prog gs32_get_and_check_model_node 的逐字段比对 ----
     * 按所选型号 S 与 OTP 部件号区(0x1FFF4070 起 128 字节, 反汇编 0x1400cd5a0 字段偏移):
     *   +0x55: Temp(低4位)/Target(高4位); +0x60: SPECGrade(低4位)/RAM高半字节;
     *   +0x61: RAM 低半字节;  +0x62: Flash;  +0x63: SYS_Freq(小端16);
     *   +0x66: CORE_Type;  +0x67: DEV_Seq(小端16)
     * 比对结果(与真实日志核对过):
     *   未烧写(seq/core/freq 全 FF 且 spec 核全1 且 +0x55/+0x62 全 FF 且 ram==0xFFF) -> 跳过, 放行
     *   seq 不同       -> "partnumber mismatch, try to select X" -> 连接失败
     *   seq 同, 其余字段有差: 板 Flash >= S Flash -> "match, but is not the same" WARN 放行
     *                        板 Flash <  S Flash -> "partnumber mismatch" -> 连接失败
     *   仅 RAM 不同 -> 静默放行 */
    {
        const std::string sel = jsonStr(cfg->extra, "part_number");
        uint8_t info[32] = {0};   /* 0x1FFF40C0..0xDF = 部件号块 +0x50..+0x6F */
        const int rc = s->dbg.readMem(0x1FFF40C0u, info, sizeof(info));
        if (rc != GS32_OK) {
            gs32::logInfo("[open] partnumber read failed rc=%d, partnumber check skipped\n", rc);
        } else {
            const uint32_t seq   = info[0x17] | (uint32_t(info[0x18]) << 8);
            const uint32_t freq  = info[0x13] | (uint32_t(info[0x14]) << 8);
            const uint32_t ram   = (uint32_t(info[0x11]) << 4) | (info[0x10] >> 4);
            const uint32_t spec  = info[0x10] & 0xF;
            const uint32_t flash = info[0x12];
            const uint32_t core  = info[0x16];
            const uint32_t temp  = info[0x5] & 0xF;
            const uint32_t tgt   = info[0x5] >> 4;
            const bool unprogrammed = seq == 0xFFFFu && core == 0xFFu && freq == 0xFFFFu &&
                                      spec == 0xFu && info[0x5] == 0xFFu &&
                                      flash == 0xFFu && ram == 0xFFFu;
            const GsModelEntry* S = nullptr;
            for (const GsModelEntry& m : kGsModels)
                if (sel == m.name) { S = &m; break; }
            if (unprogrammed) {
                gs32::logInfo("[open] target partnumber: unknown, partnumber infomation is "
                              "not programmed, use selected model %s\n",
                              sel.empty() ? "(unknown)" : sel.c_str());
            } else if (!S) {
                gs32::logInfo("[open] partnumber info: DEV_Seq=0x%04X Flash=%u Freq=%uMHz "
                              "RAM=%uKiB; 所选 %s 不在型号表中, partnumber check skipped\n",
                              unsigned(seq), unsigned(flash), unsigned(freq), unsigned(ram),
                              sel.empty() ? "(unknown)" : sel.c_str());
            } else {
                /* 目标最佳匹配(报错时提示改选): 全字段相等的表项 */
                const GsModelEntry* T = nullptr;
                for (const GsModelEntry& m : kGsModels) {
                    if (m.seq == seq && m.core == core && m.spec == spec && m.temp == temp &&
                        m.target == tgt && m.flash == flash && m.ram == ram && freq >= m.minFreq) {
                        T = &m; break;
                    }
                }
                int status = 0;
                if (S->seq != seq) {
                    status = 4;
                } else if (S->core != core || S->minFreq != freq || S->spec != spec ||
                           S->temp != temp || S->target != tgt || S->flash != flash) {
                    status = (flash >= S->flash) ? 2 : 4;
                }
                if (status == 4) {
                    g_global_error = std::string("partnumber mismatch: 目标 ") +
                        (T ? T->name : "(未知型号)") + " 与所选 " + S->name +
                        " 不匹配, try to select \"" + (T ? T->name : S->name) + "\"";
                    gs32::logInfo("[open] %s\n", g_global_error.c_str());
                    s->jtag.close();
                    delete s;
                    return GS32_ERR_CONNECT;
                }
                if (status == 2) {
                    gs32::logInfo("[open] Warn: partnumber match, but is not the same, "
                                  "try to select \"%s\" or setup gs32_model %s\n",
                                  T ? T->name : S->name, T ? T->name : S->name);
                } else {
                    gs32::logInfo("[open] partnumber check OK: %s (DEV_Seq=0x%04X Flash=%u "
                                  "Freq=%uMHz)\n",
                                  S->name, unsigned(seq), unsigned(flash), unsigned(freq));
                }
            }
        }
    }
    s->err.clear();
    *out = s;
    gs32::logInfo("[open] OK, ready for JTAG\n");
    return GS32_OK;
}

GS32LINK_EXPORT int gs32_close(gs32_handle_t h) {
    auto* s = static_cast<GsLinkState*>(h);
    if (!s) return GS32_ERR_PARAM;
    std::lock_guard<std::mutex> lk(s->mtx);
    s->jtag.close();
    delete s;
    return GS32_OK;
}

GS32LINK_EXPORT int gs32_read(gs32_handle_t h,
                              const gs32_mem_region_t* regions, uint32_t count,
                              uint8_t* out_buf, uint32_t buf_size,
                              uint32_t timeout_ms) {
    (void)timeout_ms;
    auto* s = static_cast<GsLinkState*>(h);
    if (!s || !regions || !count || !out_buf) return GS32_ERR_PARAM;
    std::lock_guard<std::mutex> lk(s->mtx);

    int rc = s->dbg.ensureReady();
    if (rc != GS32_OK) return rc;

    /* 首次读取时做一次 SBA + Abstract 路径探测(用实际监控地址) */
    if (!s->sbaDiagDone) {
        s->dbg.sbaDiag(regions[0].addr);
        s->dbg.abstractDiag(regions[0].addr);
        s->sbaDiagDone = true;
    }

    uint32_t total = 0;
    for (uint32_t i = 0; i < count; ++i) total += regions[i].size;
    if (buf_size < total) {
        s->err.set(GS32_ERR_PARAM, "out_buf too small");
        return GS32_ERR_PARAM;
    }
    /* 多变量(多 region)整体批量聚合: 单笔 USB 事务读完全部变量,
     * 消除变量间的 ftd2xx 往返间隔 */
    std::vector<gs32::RiscvDebug::MemRegion> regs(count);
    for (uint32_t i = 0; i < count; ++i)
        regs[i] = {regions[i].addr, regions[i].size};
    if (s->dbg.readRegions(regs.data(), count, out_buf)) {
        s->err.set(GS32_ERR_READ, "SBA multi-region read FAILED");
        return GS32_ERR_READ;
    }
    s->err.clear();
    return GS32_OK;
}

GS32LINK_EXPORT int gs32_write(gs32_handle_t h,
                               const gs32_mem_region_t* regions, uint32_t count,
                               const uint8_t* in_buf, uint32_t buf_size,
                               uint32_t timeout_ms) {
    (void)timeout_ms;
    auto* s = static_cast<GsLinkState*>(h);
    if (!s || !regions || !count || !in_buf) return GS32_ERR_PARAM;
    std::lock_guard<std::mutex> lk(s->mtx);

    int rc = s->dbg.ensureReady();
    if (rc != GS32_OK) return rc;

    uint32_t total = 0;
    for (uint32_t i = 0; i < count; ++i) total += regions[i].size;
    if (buf_size < total) { s->err.set(GS32_ERR_PARAM, "in_buf too small"); return GS32_ERR_PARAM; }

    const uint8_t* p = in_buf;
    for (uint32_t i = 0; i < count; ++i) {
        if (!regions[i].size) continue;
        if (s->dbg.writeMem(regions[i].addr, p, regions[i].size)) {
            char a[16];
            snprintf(a, sizeof(a), "%X", regions[i].addr);
            s->err.set(GS32_ERR_WRITE, "SBA write FAILED @0x" + std::string(a));
            return GS32_ERR_WRITE;
        }
        p += regions[i].size;
    }
    s->err.clear();
    return GS32_OK;
}

GS32LINK_EXPORT const char* gs32_last_error(gs32_handle_t h) {
    return h ? static_cast<GsLinkState*>(h)->err.text() : g_global_error.c_str();
}

/* 诊断统计: 最近一次批量读取的 FT_Write 提交耗时(ms), 采样抖动排查用 */
GS32LINK_EXPORT int gs32_last_write_ms(gs32_handle_t h, double* out_ms) {
    auto* s = static_cast<GsLinkState*>(h);
    if (!s || !out_ms) return GS32_ERR_PARAM;
    std::lock_guard<std::mutex> lk(s->mtx);
    *out_ms = s->dbg.lastWriteMs();
    return GS32_OK;
}

/* STREAM(P1): 无硬件定时采样, 返回未实现(退化为 POLL 模式) */
GS32LINK_EXPORT int gs32_config_stream(gs32_handle_t, uint32_t,
                                       const gs32_mem_region_t*, uint32_t,
                                       const gs32_flush_policy_t*) { return GS32_ERR_NOT_IMPL; }
GS32LINK_EXPORT int gs32_register_notify(gs32_handle_t, gs32_notify_cb, void*) { return GS32_ERR_NOT_IMPL; }
GS32LINK_EXPORT int gs32_start_stream(gs32_handle_t) { return GS32_ERR_NOT_IMPL; }
GS32LINK_EXPORT int gs32_stop_stream(gs32_handle_t)  { return GS32_ERR_NOT_IMPL; }

} /* extern "C" */
