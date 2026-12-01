#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commctrl.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <stdio.h>
#include <string>
#include <vector>

#include "PluginInterface.h"

#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "hid.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

// ---------------------------------------------------------------------------
// 长城 GW-EPS750SC 电源 HID 协议
//   读请求:  00 AA 7E 82 00 00 00 + 补 0 到 65 字节
//   状态应答: 00 AA 7E 81 ...
//   字段均为小端 u32，偏移见下（详见项目根 README.md）
// ---------------------------------------------------------------------------

namespace gwpsu {

constexpr USHORT kVID = 0x04D8;
constexpr USHORT kPID = 0x003F;
constexpr int kReportLen = 65;

struct Data
{
    int   vin{};
    float iin{};
    int   pin{};
    int   rpm{};
    float v5{}, v12{}, v5sb{}, v33{}, vm12{};
    int   temp{};
    float kwh{};
};

inline unsigned int U32(const BYTE* b, int o)
{
    return (unsigned int)b[o] | ((unsigned int)b[o + 1] << 8) |
           ((unsigned int)b[o + 2] << 16) | ((unsigned int)b[o + 3] << 24);
}

inline bool Parse(const BYTE* b, Data& d)
{
    if (b[1] != 0xAA || b[2] != 0x7E || b[3] != 0x81)
        return false;
    d.vin  = (int)U32(b, 4);
    d.iin  = U32(b, 8) / 1024.0f;
    d.pin  = (int)U32(b, 12);
    d.rpm  = (int)U32(b, 16);
    d.v5   = U32(b, 21) / 102.79f;
    d.v12  = U32(b, 25) / 80.46f;
    d.v5sb = U32(b, 29) / 102.85f;
    d.v33  = U32(b, 33) / 102.99f;
    d.vm12 = U32(b, 37) / 43.26f;
    d.temp = (int)U32(b, 41);
    d.kwh  = U32(b, 45) / 6000.0f;
    return true;
}

class Device
{
public:
    ~Device() { Close(); }

    bool IsOpen() const { return m_h != INVALID_HANDLE_VALUE; }

    void Close()
    {
        if (m_h != INVALID_HANDLE_VALUE)
        {
            ::CloseHandle(m_h);
            m_h = INVALID_HANDLE_VALUE;
        }
        if (m_ev)
        {
            ::CloseHandle(m_ev);
            m_ev = NULL;
        }
    }

    bool Open()
    {
        Close();
        std::wstring path = FindPath();
        if (path.empty())
            return false;

        m_h = ::CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                            OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
        if (m_h == INVALID_HANDLE_VALUE)
            return false;

        m_ev = ::CreateEventW(NULL, TRUE, FALSE, NULL);
        if (m_ev == NULL)
        {
            Close();
            return false;
        }
        return true;
    }

    // 发一帧读请求并取一帧有效应答；失败返回 false
    bool ReadStatus(Data& out)
    {
        if (m_h == INVALID_HANDLE_VALUE && !Open())
            return false;

        BYTE req[kReportLen]{ 0x00, 0xAA, 0x7E, 0x82, 0x00, 0x00, 0x00 };
        if (!Write(req))
        {
            Close();
            return false;
        }
        // 偶尔会读到上一次请求的残留帧，多取几帧直到拿到 0x81
        for (int i = 0; i < 4; ++i)
        {
            BYTE resp[kReportLen]{};
            if (!Read(resp))
                break;
            if (Parse(resp, out))
                return true;
        }
        return false;
    }

private:
    HANDLE m_h{ INVALID_HANDLE_VALUE };
    HANDLE m_ev{ NULL };

    static std::wstring FindPath()
    {
        GUID guid;
        ::HidD_GetHidGuid(&guid);
        HDEVINFO set = ::SetupDiGetClassDevsW(&guid, NULL, NULL,
                                              DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
        if (set == INVALID_HANDLE_VALUE)
            return std::wstring();

        std::wstring result;
        SP_DEVICE_INTERFACE_DATA did{};
        did.cbSize = sizeof(did);
        for (DWORD i = 0; ::SetupDiEnumDeviceInterfaces(set, NULL, &guid, i, &did); ++i)
        {
            DWORD need = 0;
            ::SetupDiGetDeviceInterfaceDetailW(set, &did, NULL, 0, &need, NULL);
            if (need == 0)
                continue;
            std::vector<BYTE> buf(need);
            auto* detail = reinterpret_cast<PSP_DEVICE_INTERFACE_DETAIL_DATA_W>(buf.data());
            detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
            if (!::SetupDiGetDeviceInterfaceDetailW(set, &did, detail, need, NULL, NULL))
                continue;

            HANDLE h = ::CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                                     OPEN_EXISTING, 0, NULL);
            if (h == INVALID_HANDLE_VALUE)
                continue;
            HIDD_ATTRIBUTES attr{};
            attr.Size = sizeof(attr);
            if (::HidD_GetAttributes(h, &attr) && attr.VendorID == kVID && attr.ProductID == kPID)
                result = detail->DevicePath;
            ::CloseHandle(h);
            if (!result.empty())
                break;
        }
        ::SetupDiDestroyDeviceInfoList(set);
        return result;
    }

    bool Write(const BYTE* frame)
    {
        if (m_ev == NULL)
            return false;
        ::ResetEvent(m_ev);
        OVERLAPPED ov{};
        ov.hEvent = m_ev;
        DWORD written = 0;
        if (!::WriteFile(m_h, frame, kReportLen, &written, &ov))
        {
            if (::GetLastError() != ERROR_IO_PENDING)
                return false;
            if (::WaitForSingleObject(m_ev, 400) != WAIT_OBJECT_0)
            {
                ::CancelIoEx(m_h, &ov);
                return false;
            }
        }
        return true;
    }

    bool Read(BYTE* out)
    {
        if (m_ev == NULL)
            return false;
        ::ResetEvent(m_ev);
        OVERLAPPED ov{};
        ov.hEvent = m_ev;
        DWORD got = 0;
        if (!::ReadFile(m_h, out, kReportLen, &got, &ov))
        {
            if (::GetLastError() != ERROR_IO_PENDING)
                return false;
            if (::WaitForSingleObject(m_ev, 400) != WAIT_OBJECT_0)
            {
                ::CancelIoEx(m_h, &ov);
                return false;
            }
            if (!::GetOverlappedResult(m_h, &ov, &got, FALSE))
                return false;
        }
        return got >= kReportLen;
    }
};

}  // namespace gwpsu

// ---------------------------------------------------------------------------
// 字段定义
// ---------------------------------------------------------------------------

enum Field
{
    F_VIN, F_IIN, F_PIN, F_RPM, F_TEMP,
    F_V12, F_V5, F_V33, F_V5SB, F_VM12, F_KWH,
    FIELD_COUNT
};

// 配置文件里用的短键名，同时也是模板占位符名（大小写不敏感）
const wchar_t* kKey[] = {
    L"VIN", L"IIN", L"PIN", L"RPM", L"TEMP",
    L"V12", L"V5", L"V33", L"V5SB", L"VM12", L"KWH"
};

const wchar_t* kLabel[] = {
    L"输入电压", L"输入电流", L"输入功率", L"转速", L"温度",
    L"+12V", L"+5V", L"+3.3V", L"+5Vsb", L"-12V", L"电量"
};

const wchar_t* kName[] = {
    L"电源-输入电压", L"电源-输入电流", L"电源-输入功率", L"电源-风扇转速", L"电源-温度",
    L"电源-+12V", L"电源-+5V", L"电源-+3.3V", L"电源-+5Vsb", L"电源--12V", L"电源-累计电量"
};

const wchar_t* kId[] = {
    L"GWPSUVIN", L"GWPSUIIN", L"GWPSUPIN", L"GWPSURPM", L"GWPSUTEMP",
    L"GWPSUV12", L"GWPSUV5", L"GWPSUV33", L"GWPSUV5SB", L"GWPSUVM12", L"GWPSUKWH"
};

const wchar_t* kUnit[] = {
    L"V", L"A", L"W", L"RPM", L"℃",
    L"V", L"V", L"V", L"V", L"V", L"kWh"
};

const wchar_t* kSample[] = {
    L"888 V", L"8.88 A", L"888 W", L"8888 RPM", L"88 ℃",
    L"88.88 V", L"8.88 V", L"8.88 V", L"8.88 V", L"88.88 V", L"8888.88 kWh"
};

// 自定义组合项（模板）最多几个
constexpr int kCustomCount = 4;

const wchar_t* kCustomId[] = { L"GWPSUT1", L"GWPSUT2", L"GWPSUT3", L"GWPSUT4" };
const wchar_t* kCustomDefaultName[] = {
    L"电源-概览", L"电源-电压", L"电源-自定义3", L"电源-自定义4"
};
const wchar_t* kCustomDefaultText[] = {
    L"{vin}V {iin}A {pin}W {rpm}RPM {temp}℃",
    L"+12V {v12}  +5V {v5}  +3.3V {v33}  +5Vsb {v5sb}  -12V {vm12}",
    L"",
    L""
};

const wchar_t* kDefaultTooltip = L"长城电源 {vin}V {iin}A {pin}W  {v12}V/{temp}℃/{rpm}RPM";

// ---------------------------------------------------------------------------
// 全局状态
// ---------------------------------------------------------------------------

gwpsu::Data g_data{};
bool    g_valid = false;
DWORD   g_last_poll = 0;
gwpsu::Device g_dev;

struct CustomDef
{
    bool         enable{};
    std::wstring name;
    std::wstring text;
};

struct Config
{
    int       order[FIELD_COUNT]{};
    bool      show[FIELD_COUNT]{};
    CustomDef custom[kCustomCount];
    std::wstring tooltip;

    void Reset()
    {
        for (int i = 0; i < FIELD_COUNT; ++i)
        {
            order[i] = i;
            show[i]  = true;
        }
        for (int i = 0; i < kCustomCount; ++i)
        {
            custom[i].enable = (i == 0);          // 默认只开第一条概览
            custom[i].name   = kCustomDefaultName[i];
            custom[i].text   = kCustomDefaultText[i];
        }
        tooltip = kDefaultTooltip;
    }
};

Config       g_cfg;
std::wstring g_cfg_dir;

// 数值（不带单位），供模板替换用
void FormatNumber(int field, wchar_t* buf, size_t n)
{
    switch (field)
    {
    case F_VIN:  swprintf_s(buf, n, L"%d", g_data.vin); break;
    case F_IIN:  swprintf_s(buf, n, L"%.2f", g_data.iin); break;
    case F_PIN:  swprintf_s(buf, n, L"%d", g_data.pin); break;
    case F_RPM:  swprintf_s(buf, n, L"%d", g_data.rpm); break;
    case F_TEMP: swprintf_s(buf, n, L"%d", g_data.temp); break;
    case F_V12:  swprintf_s(buf, n, L"%.2f", g_data.v12); break;
    case F_V5:   swprintf_s(buf, n, L"%.2f", g_data.v5); break;
    case F_V33:  swprintf_s(buf, n, L"%.2f", g_data.v33); break;
    case F_V5SB: swprintf_s(buf, n, L"%.2f", g_data.v5sb); break;
    case F_VM12: swprintf_s(buf, n, L"%.2f", g_data.vm12); break;
    case F_KWH:  swprintf_s(buf, n, L"%.2f", g_data.kwh); break;
    default:     wcscpy_s(buf, n, L"0"); break;
    }
}

// 内置单项的显示文本（数值 + 单位）
void FormatField(int field, wchar_t* buf, size_t n)
{
    if (!g_valid)
    {
        wcscpy_s(buf, n, L"--");
        return;
    }
    wchar_t num[32]{};
    FormatNumber(field, num, _countof(num));
    swprintf_s(buf, n, L"%s %s", num, kUnit[field]);
}

int KeyToField(const std::wstring& key)
{
    for (int f = 0; f < FIELD_COUNT; ++f)
        if (_wcsicmp(key.c_str(), kKey[f]) == 0)
            return f;
    return -1;
}

// 模板展开：{vin} 之类替换成数值；未知占位符原样保留
void ExpandTemplate(const std::wstring& tpl, wchar_t* out, size_t n, bool use_sample)
{
    std::wstring result;
    result.reserve(tpl.size() + 32);

    for (size_t i = 0; i < tpl.size(); ++i)
    {
        if (tpl[i] == L'{')
        {
            size_t e = tpl.find(L'}', i + 1);
            if (e != std::wstring::npos)
            {
                std::wstring key = tpl.substr(i + 1, e - i - 1);
                int f = KeyToField(key);
                if (f >= 0)
                {
                    wchar_t num[32]{};
                    if (use_sample)
                    {
                        static const wchar_t* kSampleNum[] = {
                            L"888", L"8.88", L"888", L"8888", L"88",
                            L"88.88", L"8.88", L"8.88", L"8.88", L"88.88", L"8888.88"
                        };
                        wcscpy_s(num, kSampleNum[f]);
                    }
                    else if (g_valid)
                    {
                        FormatNumber(f, num, _countof(num));
                    }
                    else
                    {
                        wcscpy_s(num, L"--");
                    }
                    result += num;
                    i = e;
                    continue;
                }
            }
        }
        result += tpl[i];
    }
    wcsncpy_s(out, n, result.c_str(), _TRUNCATE);
}

// ---------------------------------------------------------------------------
// 配置读写
// ---------------------------------------------------------------------------

std::wstring ConfigPath()
{
    std::wstring dir = g_cfg_dir;
    if (dir.empty())
    {
        wchar_t path[MAX_PATH]{};
        HMODULE hm = NULL;
        ::GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                             GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                             (LPCWSTR)&ConfigPath, &hm);
        ::GetModuleFileNameW(hm, path, MAX_PATH);
        dir = path;
        size_t p = dir.find_last_of(L"\\/");
        if (p != std::wstring::npos)
            dir.resize(p + 1);
    }
    return dir + L"GwPsuTrafficMonitor.ini";
}

std::wstring GetIniString(const wchar_t* sec, const wchar_t* key,
                          const std::wstring& def, const std::wstring& path)
{
    std::vector<wchar_t> buf(4096, 0);
    ::GetPrivateProfileStringW(sec, key, def.c_str(), buf.data(),
                               (DWORD)buf.size(), path.c_str());
    return std::wstring(buf.data());
}

void LoadConfig()
{
    g_cfg.Reset();
    std::wstring path = ConfigPath();

    // 顺序
    std::wstring order_str = GetIniString(L"Layout", L"Order", L"", path);
    if (!order_str.empty())
    {
        int parsed[FIELD_COUNT]{};
        int n = 0;
        size_t pos = 0;
        while (pos <= order_str.size() && n < FIELD_COUNT)
        {
            size_t comma = order_str.find(L',', pos);
            std::wstring tok = (comma == std::wstring::npos)
                                   ? order_str.substr(pos)
                                   : order_str.substr(pos, comma - pos);
            while (!tok.empty() && (tok.front() == L' ' || tok.front() == L'\t'))
                tok.erase(tok.begin());
            while (!tok.empty() && (tok.back() == L' ' || tok.back() == L'\t' || tok.back() == L'\r'))
                tok.pop_back();
            int f = KeyToField(tok);
            if (f >= 0)
            {
                bool dup = false;
                for (int k = 0; k < n; ++k)
                    if (parsed[k] == f)
                        dup = true;
                if (!dup)
                    parsed[n++] = f;
            }
            if (comma == std::wstring::npos)
                break;
            pos = comma + 1;
        }
        bool used[FIELD_COUNT]{};
        for (int i = 0; i < n; ++i)
            used[parsed[i]] = true;
        for (int f = 0; f < FIELD_COUNT && n < FIELD_COUNT; ++f)
            if (!used[f])
                parsed[n++] = f;
        if (n == FIELD_COUNT)
            for (int i = 0; i < FIELD_COUNT; ++i)
                g_cfg.order[i] = parsed[i];
    }

    // 显隐
    for (int f = 0; f < FIELD_COUNT; ++f)
        g_cfg.show[f] = ::GetPrivateProfileIntW(L"Layout", kKey[f], 1, path.c_str()) != 0;

    // 自定义组合项
    for (int i = 0; i < kCustomCount; ++i)
    {
        wchar_t key[32]{};
        swprintf_s(key, L"T%d_Enable", i + 1);
        g_cfg.custom[i].enable = ::GetPrivateProfileIntW(L"Custom", key,
            g_cfg.custom[i].enable ? 1 : 0, path.c_str()) != 0;

        swprintf_s(key, L"T%d_Name", i + 1);
        g_cfg.custom[i].name = GetIniString(L"Custom", key, g_cfg.custom[i].name, path);

        swprintf_s(key, L"T%d_Text", i + 1);
        g_cfg.custom[i].text = GetIniString(L"Custom", key, g_cfg.custom[i].text, path);
    }

    // 鼠标提示模板
    g_cfg.tooltip = GetIniString(L"Tooltip", L"Text", g_cfg.tooltip, path);
}

// 整份文件自己写（UTF-16LE + BOM），不用 WritePrivateProfileString：
// 那套 API 有写盘缓存，进程退出快的时候会丢尾巴（实测丢了 [Custom] 段）。
bool WriteIniText(const std::wstring& path, const std::wstring& text)
{
    HANDLE h = ::CreateFileW(path.c_str(), GENERIC_WRITE, 0, NULL,
                             CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    const wchar_t bom = 0xFEFF;
    DWORD written = 0;
    bool ok = ::WriteFile(h, &bom, sizeof(bom), &written, NULL) != FALSE;
    if (ok)
    {
        std::wstring body = text;
        body += L"\r\n";
        DWORD bytes = (DWORD)(body.size() * sizeof(wchar_t));
        ok = ::WriteFile(h, body.c_str(), bytes, &written, NULL) != FALSE && written == bytes;
    }
    ::FlushFileBuffers(h);
    ::CloseHandle(h);
    return ok;
}

void SaveConfig()
{
    std::wstring path = ConfigPath();

    std::wstring order;
    for (int i = 0; i < FIELD_COUNT; ++i)
    {
        if (i)
            order += L",";
        order += kKey[g_cfg.order[i]];
    }

    std::wstring s;
    s += L"[Layout]\r\n";
    s += L"Order=" + order + L"\r\n";
    for (int f = 0; f < FIELD_COUNT; ++f)
        s += std::wstring(kKey[f]) + (g_cfg.show[f] ? L"=1\r\n" : L"=0\r\n");

    s += L"[Custom]\r\n";
    for (int i = 0; i < kCustomCount; ++i)
    {
        wchar_t key[32]{};
        swprintf_s(key, L"T%d_Enable=", i + 1);
        s += key;
        s += (g_cfg.custom[i].enable ? L"1\r\n" : L"0\r\n");
        swprintf_s(key, L"T%d_Name=", i + 1);
        s += key;
        s += g_cfg.custom[i].name + L"\r\n";
        swprintf_s(key, L"T%d_Text=", i + 1);
        s += key;
        s += g_cfg.custom[i].text + L"\r\n";
    }

    s += L"[Tooltip]\r\n";
    s += L"Text=" + g_cfg.tooltip;

    WriteIniText(path, s);
}

bool SameConfig(const Config& a, const Config& b)
{
    for (int i = 0; i < FIELD_COUNT; ++i)
        if (a.order[i] != b.order[i])
            return false;
    for (int f = 0; f < FIELD_COUNT; ++f)
        if (a.show[f] != b.show[f])
            return false;
    for (int i = 0; i < kCustomCount; ++i)
    {
        if (a.custom[i].enable != b.custom[i].enable)
            return false;
        if (a.custom[i].name != b.custom[i].name)
            return false;
        if (a.custom[i].text != b.custom[i].text)
            return false;
    }
    return a.tooltip == b.tooltip;
}

// ---------------------------------------------------------------------------
// 显示项目
// ---------------------------------------------------------------------------

class CItem : public IPluginItem
{
public:
    // field >= 0：内置单项；custom >= 0：模板组合项
    CItem(int field, int custom) : m_field(field), m_custom(custom) {}

    const wchar_t* GetItemName() const override
    {
        if (m_custom >= 0)
        {
            const std::wstring& n = g_cfg.custom[m_custom].name;
            return n.empty() ? kCustomDefaultName[m_custom] : n.c_str();
        }
        return kName[m_field];
    }

    const wchar_t* GetItemId() const override
    {
        return m_custom >= 0 ? kCustomId[m_custom] : kId[m_field];
    }

    const wchar_t* GetItemLableText() const override
    {
        // 组合项不给标签，窗口上只显示拼好的那串，方便当"一行概览"用
        if (m_custom >= 0)
            return L"";
        return kLabel[m_field];
    }

    const wchar_t* GetItemValueText() const override
    {
        if (m_custom >= 0)
            ExpandTemplate(g_cfg.custom[m_custom].text, m_buf, _countof(m_buf), false);
        else
            FormatField(m_field, m_buf, _countof(m_buf));
        return m_buf;
    }

    const wchar_t* GetItemValueSampleText() const override
    {
        if (m_custom >= 0)
        {
            ExpandTemplate(g_cfg.custom[m_custom].text, m_sample, _countof(m_sample), true);
            return m_sample;
        }
        return kSample[m_field];
    }

private:
    int m_field{-1};
    int m_custom{-1};
    mutable wchar_t m_buf[256]{};
    mutable wchar_t m_sample[256]{};
};

// ---------------------------------------------------------------------------
// 选项设置对话框（手写 Win32，无 .rc）
// ---------------------------------------------------------------------------

namespace settings_ui {

constexpr int ID_LIST     = 1001;
constexpr int ID_UP       = 1002;
constexpr int ID_DOWN     = 1003;
constexpr int ID_SHOW_ALL = 1004;
constexpr int ID_DEFAULT  = 1005;
constexpr int ID_OK       = 1006;
constexpr int ID_CANCEL   = 1007;
constexpr int ID_TIP_EDIT = 1200;
constexpr int ID_INS_COMBO = 1201;
constexpr int ID_CUSTOM_BASE = 1100;   // 每个自定义项占 10 个 ID

const wchar_t* kClassName = L"GwPsuSettingsWnd";

// 占位符 → 中文含义（下拉列表里给用户看，选中即插入）
const int kPhCount = 11;
const wchar_t* kPhToken[kPhCount] = {
    L"{vin}",  L"{iin}",  L"{pin}",   L"{rpm}",  L"{temp}", L"{v12}",
    L"{v5}",   L"{v33}",  L"{v5sb}",  L"{vm12}", L"{kwh}"
};
const wchar_t* kPhLabel[kPhCount] = {
    L"输入电压 V", L"输入电流 A", L"输入功率 W", L"风扇转速 RPM", L"电源温度 ℃", L"+12V 输出 V",
    L"+5V 输出 V", L"+3.3V 输出 V", L"+5Vsb 输出 V", L"-12V 输出 V", L"累计电量 kWh"
};

struct Ctx
{
    HWND   hwnd{};
    HWND   list{};
    HWND   up{};
    HWND   down{};
    HWND   tip_edit{};
    HWND   ins_combo{};      // 「插入占位符」下拉
    HWND   last_edit{};      // 最后拿到焦点的编辑框，插入目标
    HWND   chk[kCustomCount]{};
    HWND   name_edit[kCustomCount]{};
    HWND   text_edit[kCustomCount]{};
    HWND   preview[kCustomCount]{};
    HFONT  font{};
    Config cfg;
    bool   ok{};
};

int g_scale = 96;
inline int S(int v) { return ::MulDiv(v, g_scale, 96); }

void FillList(Ctx* c)
{
    ListView_DeleteAllItems(c->list);
    for (int i = 0; i < FIELD_COUNT; ++i)
    {
        int f = c->cfg.order[i];
        wchar_t val[64]{};
        FormatField(f, val, _countof(val));

        LVITEMW it{};
        it.mask    = LVIF_TEXT | LVIF_PARAM;
        it.iItem   = i;
        it.lParam  = f;
        it.pszText = const_cast<LPWSTR>(kName[f]);
        ListView_InsertItem(c->list, &it);
        ListView_SetItemText(c->list, i, 1, val);
        ListView_SetCheckState(c->list, i, c->cfg.show[f]);
    }
}

void ReadChecks(Ctx* c)
{
    for (int i = 0; i < FIELD_COUNT; ++i)
    {
        int f = c->cfg.order[i];
        c->cfg.show[f] = ListView_GetCheckState(c->list, (int)i) != 0;
    }
}

void FillCustom(Ctx* c)
{
    for (int i = 0; i < kCustomCount; ++i)
    {
        ::SendMessageW(c->chk[i], BM_SETCHECK,
                       c->cfg.custom[i].enable ? BST_CHECKED : BST_UNCHECKED, 0);
        ::SetWindowTextW(c->name_edit[i], c->cfg.custom[i].name.c_str());
        ::SetWindowTextW(c->text_edit[i], c->cfg.custom[i].text.c_str());
        wchar_t prev[256]{};
        ExpandTemplate(c->cfg.custom[i].text, prev, _countof(prev), true);
        ::SetWindowTextW(c->preview[i], prev);
    }
    ::SetWindowTextW(c->tip_edit, c->cfg.tooltip.c_str());
}

void ReadCustom(Ctx* c)
{
    for (int i = 0; i < kCustomCount; ++i)
    {
        c->cfg.custom[i].enable = ::SendMessageW(c->chk[i], BM_GETCHECK, 0, 0) == BST_CHECKED;
        wchar_t buf[512]{};
        ::GetWindowTextW(c->name_edit[i], buf, _countof(buf));
        c->cfg.custom[i].name = buf;
        ::GetWindowTextW(c->text_edit[i], buf, _countof(buf));
        c->cfg.custom[i].text = buf;
    }
    wchar_t buf[512]{};
    ::GetWindowTextW(c->tip_edit, buf, _countof(buf));
    c->cfg.tooltip = buf;
}

void EnableButtons(Ctx* c)
{
    int sel = ListView_GetNextItem(c->list, -1, LVNI_SELECTED);
    ::EnableWindow(c->up,   sel > 0);
    ::EnableWindow(c->down, sel >= 0 && sel < FIELD_COUNT - 1);
}

void Move(Ctx* c, int delta)
{
    int sel = ListView_GetNextItem(c->list, -1, LVNI_SELECTED);
    if (sel < 0)
        return;
    int to = sel + delta;
    if (to < 0 || to >= FIELD_COUNT)
        return;

    ReadChecks(c);                 // 顺序会变，先按行号把勾选收回
    int tmp = c->cfg.order[sel];
    c->cfg.order[sel] = c->cfg.order[to];
    c->cfg.order[to]  = tmp;

    FillList(c);
    ListView_SetItemState(c->list, to, LVIS_SELECTED | LVIS_FOCUSED,
                          LVIS_SELECTED | LVIS_FOCUSED);
    ListView_EnsureVisible(c->list, to, FALSE);
    EnableButtons(c);
}

void BuildControls(Ctx* c)
{
    HINSTANCE hi = ::GetModuleHandleW(NULL);

    NONCLIENTMETRICSW ncm{};
    ncm.cbSize = sizeof(ncm);
    ::SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    c->font = ::CreateFontIndirectW(&ncm.lfMessageFont);

    HWND hint = ::CreateWindowExW(0, L"STATIC",
        L"上半部分：11 个内置项，勾选 = 显示，选中一行用「上移/下移」排顺序。\r\n"
        L"下半部分：可以自己拼的「组合项」，一个项目里放多个值。",
        WS_CHILD | WS_VISIBLE | SS_LEFT,
        S(12), S(8), S(616), S(38), c->hwnd, NULL, hi, NULL);

    c->list = ::CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
        S(12), S(50), S(616), S(210), c->hwnd, (HMENU)(INT_PTR)ID_LIST, hi, NULL);
    ListView_SetExtendedListViewStyle(c->list,
        LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);

    LVCOLUMNW col{};
    col.mask     = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    col.pszText  = const_cast<LPWSTR>(L"项目");
    col.cx       = S(250);
    col.iSubItem = 0;
    ListView_InsertColumn(c->list, 0, &col);
    col.pszText  = const_cast<LPWSTR>(L"当前值");
    col.cx       = S(340);
    col.iSubItem = 1;
    ListView_InsertColumn(c->list, 1, &col);

    HWND custom_hint = ::CreateWindowExW(0, L"STATIC",
        L"组合项模板：可直接键入 {vin}，也可右侧下拉插入",
        WS_CHILD | WS_VISIBLE | SS_LEFT,
        S(12), S(266), S(348), S(18), c->hwnd, NULL, hi, NULL);

    c->ins_combo = ::CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
        S(364), S(261), S(264), S(300), c->hwnd, (HMENU)(INT_PTR)ID_INS_COMBO, hi, NULL);
    ::SendMessageW(c->ins_combo, CB_ADDSTRING, 0, (LPARAM)L"点这里插入占位符 ▼");
    for (int i = 0; i < kPhCount; ++i)
    {
        std::wstring line = std::wstring(kPhToken[i]) + L"  " + kPhLabel[i];
        ::SendMessageW(c->ins_combo, CB_ADDSTRING, 0, (LPARAM)line.c_str());
    }
    ::SendMessageW(c->ins_combo, CB_SETCURSEL, 0, 0);

    for (int i = 0; i < kCustomCount; ++i)
    {
        int y = 288 + i * 28;
        int base = ID_CUSTOM_BASE + i * 10;

        c->chk[i] = ::CreateWindowExW(0, L"BUTTON", L"启用",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
            S(12), S(y + 3), S(56), S(22), c->hwnd, (HMENU)(INT_PTR)(base + 1), hi, NULL);
        c->name_edit[i] = ::CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            S(70), S(y), S(100), S(24), c->hwnd, (HMENU)(INT_PTR)(base + 2), hi, NULL);
        c->text_edit[i] = ::CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            S(176), S(y), S(320), S(24), c->hwnd, (HMENU)(INT_PTR)(base + 3), hi, NULL);
        c->preview[i] = ::CreateWindowExW(0, L"STATIC", L"",
            WS_CHILD | WS_VISIBLE | SS_LEFT | SS_ENDELLIPSIS,
            S(502), S(y + 4), S(126), S(18), c->hwnd, NULL, hi, NULL);
    }

    HWND tip_label = ::CreateWindowExW(0, L"STATIC",
        L"鼠标悬停提示（留空 = 不显示这一行）",
        WS_CHILD | WS_VISIBLE | SS_LEFT,
        S(12), S(404), S(616), S(18), c->hwnd, NULL, hi, NULL);
    c->tip_edit = ::CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        S(12), S(424), S(616), S(24), c->hwnd, (HMENU)(INT_PTR)ID_TIP_EDIT, hi, NULL);

    c->up   = ::CreateWindowExW(0, L"BUTTON", L"上移",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        S(12), S(458), S(56), S(26), c->hwnd, (HMENU)(INT_PTR)ID_UP, hi, NULL);
    c->down = ::CreateWindowExW(0, L"BUTTON", L"下移",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        S(76), S(458), S(56), S(26), c->hwnd, (HMENU)(INT_PTR)ID_DOWN, hi, NULL);
    HWND showAll = ::CreateWindowExW(0, L"BUTTON", L"全部显示",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        S(146), S(458), S(80), S(26), c->hwnd, (HMENU)(INT_PTR)ID_SHOW_ALL, hi, NULL);
    HWND restore = ::CreateWindowExW(0, L"BUTTON", L"恢复默认",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        S(234), S(458), S(80), S(26), c->hwnd, (HMENU)(INT_PTR)ID_DEFAULT, hi, NULL);
    HWND ok = ::CreateWindowExW(0, L"BUTTON", L"确定",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        S(476), S(498), S(72), S(28), c->hwnd, (HMENU)(INT_PTR)ID_OK, hi, NULL);
    HWND cancel = ::CreateWindowExW(0, L"BUTTON", L"取消",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        S(556), S(498), S(72), S(28), c->hwnd, (HMENU)(INT_PTR)ID_CANCEL, hi, NULL);

    std::vector<HWND> all{ hint, c->list, custom_hint, c->ins_combo, tip_label, c->tip_edit,
                           c->up, c->down, showAll, restore, ok, cancel };
    for (int i = 0; i < kCustomCount; ++i)
    {
        all.push_back(c->chk[i]);
        all.push_back(c->name_edit[i]);
        all.push_back(c->text_edit[i]);
        all.push_back(c->preview[i]);
    }
    for (HWND h : all)
        ::SendMessageW(h, WM_SETFONT, (WPARAM)c->font, TRUE);
}

void OnCustomEditChanged(Ctx* c, int id)
{
    int rel = id - ID_CUSTOM_BASE;
    int idx  = rel / 10;
    int kind = rel % 10;
    if (idx < 0 || idx >= kCustomCount || kind != 3)   // 只关心模板输入框
        return;

    wchar_t buf[512]{};
    ::GetWindowTextW(c->text_edit[idx], buf, _countof(buf));
    wchar_t prev[256]{};
    ExpandTemplate(buf, prev, _countof(prev), true);
    ::SetWindowTextW(c->preview[idx], prev);
}

void InsertPlaceholder(Ctx* c)
{
    int sel = (int)::SendMessageW(c->ins_combo, CB_GETCURSEL, 0, 0);
    ::SendMessageW(c->ins_combo, CB_SETCURSEL, 0, 0);   // 复位回提示项
    if (sel <= 0 || sel > kPhCount)
        return;

    HWND target = c->last_edit;
    if (!target)
        target = c->text_edit[0];
    ::SendMessageW(target, EM_REPLACESEL, TRUE, (LPARAM)kPhToken[sel - 1]);
    ::SetFocus(target);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    Ctx* c = reinterpret_cast<Ctx*>(::GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg)
    {
    case WM_CREATE:
    {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        c = reinterpret_cast<Ctx*>(cs->lpCreateParams);
        ::SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)c);
        c->hwnd = hwnd;
        BuildControls(c);
        FillList(c);
        FillCustom(c);
        ListView_SetItemState(c->list, 0, LVIS_SELECTED | LVIS_FOCUSED,
                              LVIS_SELECTED | LVIS_FOCUSED);
        EnableButtons(c);
        return 0;
    }
    case WM_COMMAND:
    {
        if (!c)
            break;
        int id   = LOWORD(wp);
        int code = HIWORD(wp);

        if (code == EN_CHANGE && id > ID_CUSTOM_BASE && id < ID_CUSTOM_BASE + kCustomCount * 10)
        {
            OnCustomEditChanged(c, id);
            return 0;
        }

        // 记录最后获得焦点的编辑框，作为「插入占位符」的落点
        if (code == EN_SETFOCUS)
        {
            if (id == ID_TIP_EDIT || (id > ID_CUSTOM_BASE && id < ID_CUSTOM_BASE + kCustomCount * 10))
                c->last_edit = reinterpret_cast<HWND>(lp);
            return 0;
        }

        if (id == ID_INS_COMBO && code == CBN_SELCHANGE)
        {
            InsertPlaceholder(c);
            return 0;
        }

        switch (id)
        {
        case ID_UP:       Move(c, -1); break;
        case ID_DOWN:     Move(c, +1); break;
        case ID_SHOW_ALL:
            for (int i = 0; i < FIELD_COUNT; ++i)
                ListView_SetCheckState(c->list, i, TRUE);
            ReadChecks(c);
            break;
        case ID_DEFAULT:
            c->cfg.Reset();
            FillList(c);
            FillCustom(c);
            ListView_SetItemState(c->list, 0, LVIS_SELECTED | LVIS_FOCUSED,
                                  LVIS_SELECTED | LVIS_FOCUSED);
            EnableButtons(c);
            break;
        case ID_OK:
            ReadChecks(c);
            ReadCustom(c);
            c->ok = true;
            ::DestroyWindow(hwnd);
            break;
        case ID_CANCEL:
            ::DestroyWindow(hwnd);
            break;
        default:
            break;
        }
        return 0;
    }
    case WM_NOTIFY:
    {
        auto* nm = reinterpret_cast<NMHDR*>(lp);
        if (c && nm->idFrom == ID_LIST && nm->code == LVN_ITEMCHANGED)
            EnableButtons(c);
        return 0;
    }
    case WM_CLOSE:
        ::DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (c && c->font)
        {
            ::DeleteObject(c->font);
            c->font = NULL;
        }
        ::PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return ::DefWindowProcW(hwnd, msg, wp, lp);
}

int DpiScale(HWND ref)
{
    HDC dc = ::GetDC(ref);
    int dpi = dc ? ::GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc)
        ::ReleaseDC(ref, dc);
    return dpi > 0 ? dpi : 96;
}

// 返回 true 表示用户点了确定
bool Run(HWND parent, Config& cfg)
{
    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC  = ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES;
    ::InitCommonControlsEx(&icc);

    Ctx c;
    c.cfg   = cfg;
    g_scale = DpiScale(parent);
    c.cfg   = cfg;

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = ::GetModuleHandleW(NULL);
    wc.hCursor       = ::LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kClassName;
    if (!::RegisterClassExW(&wc) && ::GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return false;

    RECT rc{ 0, 0, S(640), S(538) };
    ::AdjustWindowRect(&rc, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;

    RECT pr{ 0, 0, 800, 600 };
    if (parent)
        ::GetWindowRect(parent, &pr);
    else
        ::SystemParametersInfoW(SPI_GETWORKAREA, 0, &pr, 0);

    int x = pr.left + ((pr.right - pr.left) - w) / 2;
    int y = pr.top + ((pr.bottom - pr.top) - h) / 2;
    if (y < 0)
        y = 0;

    HWND hwnd = ::CreateWindowExW(WS_EX_DLGMODALFRAME, kClassName, L"长城电源插件设置",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        x, y, w, h, parent, NULL, ::GetModuleHandleW(NULL), &c);
    if (hwnd == NULL)
        return false;

    if (parent)
        ::EnableWindow(parent, FALSE);
    ::SetForegroundWindow(hwnd);

    MSG msg{};
    while (::GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE)
        {
            ::PostMessageW(hwnd, WM_CLOSE, 0, 0);
            continue;
        }
        if (!::IsDialogMessageW(hwnd, &msg))
        {
            ::TranslateMessage(&msg);
            ::DispatchMessageW(&msg);
        }
    }

    if (parent)
    {
        ::EnableWindow(parent, TRUE);
        ::SetActiveWindow(parent);
    }

    if (c.ok)
    {
        cfg = c.cfg;
        return true;
    }
    return false;
}

}  // namespace settings_ui

// ---------------------------------------------------------------------------
// 插件
// ---------------------------------------------------------------------------

class CPlugin : public ITMPlugin
{
public:
    ~CPlugin()
    {
        for (auto* p : m_items)
            delete p;
        g_dev.Close();
    }

    int GetAPIVersion() const override { return 7; }

    IPluginItem* GetItem(int index) override
    {
        EnsureBuilt();
        if (index < 0 || index >= (int)m_items.size())
            return nullptr;
        return m_items[index];
    }

    void OnExtenedInfo(ExtendedInfoIndex index, const wchar_t* data) override
    {
        if (index == EI_CONFIG_DIR && data)
        {
            g_cfg_dir = data;
            if (!g_cfg_dir.empty() && g_cfg_dir.back() != L'\\' && g_cfg_dir.back() != L'/')
                g_cfg_dir += L'\\';
        }
    }

    void DataRequired() override
    {
        DWORD now = ::GetTickCount();
        if (now - g_last_poll < 500)
            return;
        g_last_poll = now;

        gwpsu::Data d{};
        if (g_dev.ReadStatus(d))
        {
            g_data  = d;
            g_valid = true;
            m_fail_count = 0;
        }
        else
        {
            if (++m_fail_count >= 2)
            {
                g_dev.Close();
                g_valid = false;
                m_fail_count = 0;
            }
        }
    }

    OptionReturn ShowOptionsDialog(void* hParent) override
    {
        LoadConfig();
        Config before = g_cfg;

        if (!settings_ui::Run(reinterpret_cast<HWND>(hParent), g_cfg))
            return OR_OPTION_UNCHANGED;

        if (SameConfig(before, g_cfg))
            return OR_OPTION_UNCHANGED;

        SaveConfig();
        LoadConfig();     // 让鼠标提示与组合项立刻按新设置重算

        ::MessageBoxW(reinterpret_cast<HWND>(hParent),
            L"设置已保存到 plugins\\GwPsuTrafficMonitor.ini。\n\n"
            L"鼠标悬停提示、组合项的内容会立刻跟着变；\n"
            L"显示项目的增删和顺序，要重启 TrafficMonitor 才会变。",
            L"长城电源插件", MB_ICONINFORMATION | MB_OK);
        return OR_OPTION_CHANGED;
    }

    const wchar_t* GetInfo(PluginInfoIndex index) override
    {
        switch (index)
        {
        case TMI_NAME:        return L"长城电源监控";
        case TMI_DESCRIPTION: return L"显示长城 GW-EPS750SC 电源的电压/电流/功率/温度/转速/电量；右键「插件选项」可排顺序、关掉不要的项，还能自己拼组合项";
        case TMI_AUTHOR:      return L"local";
        case TMI_COPYRIGHT:   return L"";
        case TMI_VERSION:     return L"1.2.0";
        case TMI_URL:         return L"";
        default:              return L"";
        }
    }

    const wchar_t* GetTooltipInfo() override
    {
        EnsureBuilt();
        if (g_cfg.tooltip.empty())
            return L"";
        if (!g_valid)
            return L"长城电源：未连接";
        ExpandTemplate(g_cfg.tooltip, m_tip, _countof(m_tip), false);
        return m_tip;
    }

private:
    std::vector<IPluginItem*> m_items;
    bool m_built = false;
    int  m_fail_count = 0;
    wchar_t m_tip[512]{};

    // 宿主在插件加载时枚举一次 GetItem，顺序与显隐都在这一层决定
    void EnsureBuilt()
    {
        if (m_built)
            return;
        m_built = true;
        LoadConfig();
        for (int i = 0; i < FIELD_COUNT; ++i)
        {
            int f = g_cfg.order[i];
            if (g_cfg.show[f])
                m_items.push_back(new CItem(f, -1));
        }
        for (int i = 0; i < kCustomCount; ++i)
        {
            if (g_cfg.custom[i].enable && !g_cfg.custom[i].text.empty())
                m_items.push_back(new CItem(-1, i));
        }
    }
};

// ---------------------------------------------------------------------------

static CPlugin g_plugin;

extern "C" __declspec(dllexport) ITMPlugin* TMPluginGetInstance()
{
    return &g_plugin;
}
