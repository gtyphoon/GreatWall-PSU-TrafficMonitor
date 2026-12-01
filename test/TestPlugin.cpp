// 插件冒烟测试：模拟 TrafficMonitor 的加载流程
//   LoadLibrary -> GetProcAddress("TMPluginGetInstance") -> GetAPIVersion
//   -> OnInitialize / OnExtenedInfo(EI_CONFIG_DIR) -> GetInfo -> GetItem(0..N)
//   -> DataRequired -> 打印每个项目的文本
//
// 用法：
//   TestPlugin.exe <dll路径>                 正常流程，打印 11 项
//   TestPlugin.exe <dll路径> --cfgdir <dir>   指定配置目录（模拟 EI_CONFIG_DIR）
//   TestPlugin.exe <dll路径> --options        弹出插件的选项设置对话框（手动关掉后退出）
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string>
#include <locale.h>
#include "PluginInterface.h"

typedef ITMPlugin* (*PF_GETINSTANCE)();

static LRESULT CALLBACK HostWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    return ::DefWindowProcW(hwnd, msg, wp, lp);
}

int wmain(int argc, wchar_t** argv)
{
    _wsetlocale(LC_ALL, L"");
    // 注意：控制台用 CP_UTF8 时，若宿主 cmd 是 936，中文会花屏；这里不改代码页，直接写宽字符
    const wchar_t* dll = (argc > 1) ? argv[1] : L"..\\..\\GwPsuTrafficMonitor.dll";
    std::wstring cfg_dir;
    bool want_options = false;
    for (int i = 2; i < argc; ++i)
    {
        if (wcscmp(argv[i], L"--options") == 0)
            want_options = true;
        else if (wcscmp(argv[i], L"--cfgdir") == 0 && i + 1 < argc)
            cfg_dir = argv[++i];
    }

    HMODULE mod = ::LoadLibraryW(dll);
    if (mod == NULL)
    {
        wprintf(L"LoadLibrary 失败: %s (err=%lu)\n", dll, ::GetLastError());
        return 1;
    }
    auto get_instance = (PF_GETINSTANCE)::GetProcAddress(mod, "TMPluginGetInstance");
    if (get_instance == NULL)
    {
        wprintf(L"找不到导出函数 TMPluginGetInstance\n");
        return 2;
    }
    ITMPlugin* plugin = get_instance();
    if (plugin == nullptr)
    {
        wprintf(L"TMPluginGetInstance 返回空\n");
        return 3;
    }

    wprintf(L"API 版本: %d\n", plugin->GetAPIVersion());
    if (plugin->GetAPIVersion() >= 7)
        plugin->OnInitialize(nullptr);
    if (!cfg_dir.empty())
    {
        if (!cfg_dir.empty() && cfg_dir.back() != L'\\' && cfg_dir.back() != L'/')
            cfg_dir += L'\\';
        plugin->OnExtenedInfo(ITMPlugin::EI_CONFIG_DIR, cfg_dir.c_str());
        wprintf(L"配置目录: %s\n", cfg_dir.c_str());
    }

    for (int i = 0; i < ITMPlugin::TMI_MAX; ++i)
        wprintf(L"info[%d]: %s\n", i, plugin->GetInfo((ITMPlugin::PluginInfoIndex)i));

    if (want_options)
    {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = HostWndProc;
        wc.hInstance = ::GetModuleHandleW(NULL);
        wc.lpszClassName = L"TestHostWnd";
        ::RegisterClassExW(&wc);
        HWND host = ::CreateWindowExW(0, L"TestHostWnd", L"测试宿主", WS_OVERLAPPEDWINDOW,
                                      100, 100, 400, 300, NULL, NULL, wc.hInstance, NULL);
        ::ShowWindow(host, SW_SHOW);
        plugin->DataRequired();
        auto rtn = plugin->ShowOptionsDialog(host);
        wprintf(L"ShowOptionsDialog 返回: %d (0=changed,1=unchanged,2=not provided)\n", (int)rtn);
        ::DestroyWindow(host);
        ::FreeLibrary(mod);
        return 0;
    }

    int count = 0;
    while (plugin->GetItem(count) != nullptr)
        ++count;
    wprintf(L"显示项目个数: %d\n", count);

    // 连续取 3 次数据，每次间隔 800ms
    for (int round = 0; round < 3; ++round)
    {
        ::Sleep(round == 0 ? 200 : 800);
        plugin->DataRequired();
        wprintf(L"--- 第 %d 次刷新 ---\n", round + 1);
        for (int i = 0; i < count; ++i)
        {
            IPluginItem* item = plugin->GetItem(i);
            wprintf(L"  %-16s %-12s %-12s id=%s\n",
                    item->GetItemName(), item->GetItemLableText(),
                    item->GetItemValueText(), item->GetItemId());
        }
        wprintf(L"  tooltip: %s\n", plugin->GetTooltipInfo());
    }

    ::FreeLibrary(mod);
    return 0;
}
