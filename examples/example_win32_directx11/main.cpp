// Dear ImGui: standalone example application for Windows API + DirectX 11

// Learn about Dear ImGui:
// - FAQ                  https://dearimgui.com/faq
// - Getting Started      https://dearimgui.com/getting-started
// - Documentation        https://dearimgui.com/docs (same as your local docs/ folder).
// - Introduction, links and more at the top of imgui.cpp

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")

#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"
#include <d3d11.h>
#include <tchar.h>

#include <thread>
#include <atomic>
#include <mutex>
#include <queue>
#include <optional>
#include <unordered_map>
#include <vector>
#include <string>
#include <cstring>

#include <windows.h>
#include <mmsystem.h>
#pragma comment(lib, "winmm.lib")

template<typename T>
class TSQueue {
public:
    void push(T v) {
        std::lock_guard<std::mutex> lock(m_);
        q_.push(std::move(v));
    }
    bool try_pop(T& out) {
        std::lock_guard<std::mutex> lock(m_);
        if (q_.empty()) return false;
        out = std::move(q_.front());
        q_.pop();
        return true;
    }
private:
    std::mutex m_;
    std::queue<T> q_;
};


enum class EventType { Connected, Disconnected, BroadcastMsg, DMMsg, UserList, Error };

struct Event {
    EventType type{};
    std::string from;
    std::string to;
    std::string text;
    std::vector<std::string> users;
};

static std::vector<std::string> Split(const std::string& s, char delim) {
    std::vector<std::string> out;
    size_t start = 0;
    while (true) {

        size_t p = s.find(delim, start);
        if (p == std::string::npos) { out.push_back(s.substr(start)); break; }
        out.push_back(s.substr(start, p - start));
        start = p + 1;
    }
    return out;
}


class ChatClient {
public:
    ~ChatClient() {
        Disconnect();
    }

    bool IsConnected() const {
        return connected_;
    }

    bool Connect(const char* ip, int port, const std::string& name) {
        if (connected_) return true;

        if (name.empty())
        {

            inEvents_.push(Event{ EventType::Error, "", "", "Name is empty" });
            return false;
        }
        name_ = name;

        WSADATA wsa{};
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        {

            inEvents_.push(Event{ EventType::Error, "", "", "WSAStartup failed" });
            return false;
        }

        sock_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (sock_ == INVALID_SOCKET)
        {

            inEvents_.push(Event{ EventType::Error, "", "", "socket() failed" });

            WSACleanup();
            return false;
        }

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons((u_short)port);

        if (inet_pton(AF_INET, ip, &addr.sin_addr) != 1)
        {
            inEvents_.push(Event{ EventType::Error, "", "", "Invalid IP" });

            closesocket(sock_);
            sock_ = INVALID_SOCKET;

            WSACleanup();
            return false;
        }

        if (connect(sock_, (sockaddr*)&addr, sizeof(addr)) != 0)
        {
            inEvents_.push(Event{ EventType::Error, "", "", "connect() failed" });

            closesocket(sock_);
            sock_ = INVALID_SOCKET;

            WSACleanup();
            return false;
        }

        running_ = true;
        connected_ = true;
        recvThread_ = std::thread(&ChatClient::RecvLoop, this);

        SendRaw("Join|" + name_ + "\n");

        inEvents_.push(Event{ EventType::Connected });
        return true;
    }

    void Disconnect() {
        if (!connected_ && sock_ == INVALID_SOCKET) return;

        running_ = false;

        if (sock_ != INVALID_SOCKET)
        {
            shutdown(sock_, SD_BOTH);
            closesocket(sock_);
            sock_ = INVALID_SOCKET;
        }

        if (recvThread_.joinable())
        {
            recvThread_.join();
        }


        if (connected_)
        {
            connected_ = false;
            WSACleanup();
        }

        //inEvents_.push(Event{ EventType::Disconnected });
    }

    void SendBroadcast(const std::string& msg) {
        if (!connected_) return;

        SendRaw("Broadcast|" + name_ + "|" + msg + "\n");
    }

    void SendDM(const std::string& to, const std::string& msg) {
        if (!connected_) return;
        SendRaw("DM|" + name_ + "|" + to + "|" + msg + "\n");
    }

    bool PollEvent(Event& out) {
        return inEvents_.try_pop(out);
    }



private:
    void SendRaw(const std::string& s) {
        if (sock_ == INVALID_SOCKET) return;
        send(sock_, s.c_str(), (int)s.size(), 0);
    }

    void RecvLoop() {
        std::string buffer;
        buffer.reserve(4096);

        char temp[1024];

        while (running_) {
            int n = recv(sock_, temp, (int)sizeof(temp), 0);
            if (n <= 0) break;

            buffer.append(temp, temp + n);

            size_t pos;

            while ((pos = buffer.find('\n')) != std::string::npos)
            {
                std::string line = buffer.substr(0, pos);
                buffer.erase(0, pos + 1);

                if (!line.empty() && line.back() == '\r')
                {
                    line.pop_back();
                }
                    
                if (!line.empty())
                {
                    ParseLine(line);
                }
            }
        }

        running_ = false;
        connected_ = false;
        inEvents_.push(Event{ EventType::Disconnected });
    }

    void ParseLine(const std::string& line) {
        auto parts = Split(line, '|');
        if (parts.empty())
        {
            return;
        }

        if (parts[0] == "Userlist" && parts.size() >= 2)
        {
            Event e{ EventType::UserList };
            e.users = Split(parts[1], ',');
            inEvents_.push(std::move(e));
        }
        else if (parts[0] == "Broadcast" && parts.size() >= 3)
        {
            Event e{ EventType::BroadcastMsg };
            e.from = parts[1];
            e.text = parts[2];
            inEvents_.push(std::move(e));
        }
        else if (parts[0] == "DM" && parts.size() >= 4)
        {
            Event e{ EventType::DMMsg };
            e.from = parts[1];
            e.to = parts[2];

            e.text = parts[3];
            inEvents_.push(std::move(e));
        }
        else {
            inEvents_.push(Event{ EventType::Error, "", "", "Unknown packet: " + line });
        }
    }

private:
    SOCKET sock_ = INVALID_SOCKET;

    std::thread recvThread_;
    std::atomic<bool> running_{ false };
    std::atomic<bool> connected_{ false };

    std::string name_;

    TSQueue<Event> inEvents_;
};

static void PlayMsgSound(bool isDM) {
    const wchar_t* file = isDM ? L"sound1.wav" : L"sound2.wav";

    PlaySoundW(file, NULL, SND_FILENAME | SND_ASYNC | SND_NODEFAULT);
}


// Data
static ID3D11Device* g_pd3dDevice = nullptr;
static ID3D11DeviceContext* g_pd3dDeviceContext = nullptr;
static IDXGISwapChain* g_pSwapChain = nullptr;
static bool                     g_SwapChainOccluded = false;
static UINT                     g_ResizeWidth = 0, g_ResizeHeight = 0;
static ID3D11RenderTargetView* g_mainRenderTargetView = nullptr;

// Forward declarations of helper functions
bool CreateDeviceD3D(HWND hWnd);
void CleanupDeviceD3D();
void CreateRenderTarget();
void CleanupRenderTarget();
LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

// Main code
int main(int, char**)
{
    // Make process DPI aware and obtain main monitor scale
    ImGui_ImplWin32_EnableDpiAwareness();
    float main_scale = ImGui_ImplWin32_GetDpiScaleForMonitor(::MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY));

    // Create application window
    WNDCLASSEXW wc = { sizeof(wc), CS_CLASSDC, WndProc, 0L, 0L, GetModuleHandle(nullptr), nullptr, nullptr, nullptr, nullptr, L"ImGui Example", nullptr };
    ::RegisterClassExW(&wc);
    HWND hwnd = ::CreateWindowW(wc.lpszClassName, L"Dear ImGui DirectX11 Example", WS_OVERLAPPEDWINDOW, 100, 100, (int)(1280 * main_scale), (int)(800 * main_scale), nullptr, nullptr, wc.hInstance, nullptr);

    if (!CreateDeviceD3D(hwnd))
    {
        CleanupDeviceD3D();
        ::UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return 1;
    }

    // Show the window
    ::ShowWindow(hwnd, SW_SHOWDEFAULT);
    ::UpdateWindow(hwnd);

    // Setup Dear ImGui context
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO(); (void)io;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;     // Enable Keyboard Controls
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;      // Enable Gamepad Controls

    // Setup Dear ImGui style
    ImGui::StyleColorsDark();
    //ImGui::StyleColorsLight();

    // Setup scaling
    ImGuiStyle& style = ImGui::GetStyle();
    style.ScaleAllSizes(main_scale);        // Bake a fixed style scale. (until we have a solution for dynamic style scaling, changing this requires resetting Style + calling this again)
    style.FontScaleDpi = main_scale;        // Set initial font scale. (in docking branch: using io.ConfigDpiScaleFonts=true automatically overrides this for every window depending on the current monitor)

    // Setup Platform/Renderer backends
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);

    //chat ui state
    ChatClient client;

    static char ipBuf[64] = "127.0.0.1";
    static int  port = 65432;
    static char nameBuf[64] = "Dayang";

    struct ChatLine { std::string who, text; };
    static std::vector<ChatLine> mainChat;
    static std::vector<std::string> users;

    static std::unordered_map<std::string, std::vector<ChatLine>> dmChats;
    static std::unordered_map<std::string, bool> dmOpen;
    static std::unordered_map<std::string, std::string> dmDraft;

    static char mainDraft[256] = "";

    bool show_demo_window = false; 
    ImVec4 clear_color = ImVec4(0.15f, 0.15f, 0.18f, 1.00f);

    // Main loop
    bool done = false;
    while (!done)
    {
        // Poll and handle messages (inputs, window resize, etc.)
        // See the WndProc() function below for our to dispatch events to the Win32 backend.
        MSG msg;
        while (::PeekMessage(&msg, nullptr, 0U, 0U, PM_REMOVE))
        {
            ::TranslateMessage(&msg);
            ::DispatchMessage(&msg);
            if (msg.message == WM_QUIT)
                done = true;
        }
        if (done)
            break;

        // Handle window being minimized or screen locked
        if (g_SwapChainOccluded && g_pSwapChain->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED)
        {
            ::Sleep(10);
            continue;
        }
        g_SwapChainOccluded = false;

        // Handle window resize (we don't resize directly in the WM_SIZE handler)
        if (g_ResizeWidth != 0 && g_ResizeHeight != 0)
        {
            CleanupRenderTarget();
            g_pSwapChain->ResizeBuffers(0, g_ResizeWidth, g_ResizeHeight, DXGI_FORMAT_UNKNOWN, 0);
            g_ResizeWidth = g_ResizeHeight = 0;
            CreateRenderTarget();
        }

        // Start the Dear ImGui frame
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        Event e;
        while (client.PollEvent(e)) {
            if (e.type == EventType::Connected)
            {
                mainChat.push_back({ "System", "Connected." });
            }
            else if (e.type == EventType::Disconnected)
            {
                mainChat.push_back({ "System", "Disconnected." });
                users.clear();
            }
            else if (e.type == EventType::UserList)
            {
                users = e.users;
            }
            else if (e.type == EventType::BroadcastMsg)
            {
                if (e.from == "Server" && e.text.find("Welcome!") != std::string::npos)
                {
                    continue;
                }

                mainChat.push_back({ e.from, e.text });
                PlayMsgSound(false);
            }
            else if (e.type == EventType::DMMsg)
            {
                dmChats[e.from].push_back({ e.from, e.text });
                dmOpen[e.from] = true;
                PlayMsgSound(true);
            }
            else if (e.type == EventType::Error)
            {
                mainChat.push_back({ "Error", e.text });
            }
        }

        if (show_demo_window)
        {
            ImGui::ShowDemoWindow(&show_demo_window);
        }


        //Chat Window
        ImGui::SetNextWindowSize(ImVec2(1050, 650), ImGuiCond_Once);
        ImGui::Begin("Chat Client", nullptr, ImGuiWindowFlags_NoCollapse);

        //connect bar
        ImGui::Text("Server:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(180);
        ImGui::InputText("##ip", ipBuf, sizeof(ipBuf));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(90);
        ImGui::InputInt("##port", &port);
        ImGui::SameLine();
        ImGui::Text("Name:");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(140);
        ImGui::InputText("##name", nameBuf, sizeof(nameBuf));

        ImGui::SameLine();
        if (!client.IsConnected())
        {
            if (ImGui::Button("Connect"))
            {
                bool ok = client.Connect(ipBuf, port, nameBuf);
                if (!ok)
                {
                    mainChat.push_back({ "System", "Connect failed (see Error lines)." });
                }
            }
        }
        else {
            if (ImGui::Button("Disconnect"))
            {
                client.Disconnect();
            }
        }

        ImGui::SameLine();
        ImGui::Checkbox("Demo Window", &show_demo_window);
        ImGui::Separator();
        ImGui::BeginChild("left_users", ImVec2(240, 0), true);
        ImGui::Text("Online Users");
        ImGui::Separator();
        for (auto& u : users) {

            if (u.empty()) continue;

            if (u == nameBuf) continue;

            if (ImGui::Selectable(u.c_str()))
            {
                dmOpen[u] = true;
            }
        }
        ImGui::EndChild();

        ImGui::SameLine();

        ImGui::BeginChild("right_chat", ImVec2(0, 0), false);
        ImGui::BeginChild("main_chat", ImVec2(0, -ImGui::GetFrameHeightWithSpacing() - 6), true);

        for (auto& line : mainChat) {
            ImGui::Text("%s: %s", line.who.c_str(), line.text.c_str());
        }

        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) {
            ImGui::SetScrollHereY(1.0f);
        }

        ImGui::EndChild();

        ImGui::Text("Message");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-80);
        ImGui::InputText("##mainDraft", mainDraft, sizeof(mainDraft));
        ImGui::SameLine();
        if (ImGui::Button("Send"))
        {
            if (client.IsConnected() && mainDraft[0])
            {
                client.SendBroadcast(mainDraft);

                mainDraft[0] = 0;
            }
        }


        ImGui::EndChild();
        ImGui::End();

        //DM windows
        for (auto& kv : dmOpen) {
            const std::string& who = kv.first;
            bool& open = kv.second;

            if (!open || who.empty()) continue;

            std::string title = "DM: " + who;
            ImGui::SetNextWindowSize(ImVec2(420, 320), ImGuiCond_Once);

            if (ImGui::Begin(title.c_str(), &open))
            {
                auto& history = dmChats[who];

                ImGui::BeginChild(("dmhist_" + who).c_str(), ImVec2(0, -ImGui::GetFrameHeightWithSpacing() - 6), true);
                for (auto& line : history)
                {
                    ImGui::Text("%s: %s", line.who.c_str(), line.text.c_str());
                }
                if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY())
                {
                    ImGui::SetScrollHereY(1.0f);
                }

                ImGui::EndChild();

                std::string& draft = dmDraft[who];
                static char dmBuf[256];
                std::memset(dmBuf, 0, sizeof(dmBuf));
                if (!draft.empty())
                {
                    strncpy_s(dmBuf, draft.c_str(), sizeof(dmBuf) - 1);
                }

                ImGui::SetNextItemWidth(-110);
                if (ImGui::InputText(("##dmIn_" + who).c_str(), dmBuf, sizeof(dmBuf)))
                {
                    draft = dmBuf;
                }


                ImGui::SameLine();
                if (ImGui::Button(("Send##" + who).c_str()))
                {
                    if (!client.IsConnected())
                    {
                        mainChat.push_back({ "System", "Not connected." });
                    }
                    else if (who == nameBuf)
                    {

                        mainChat.push_back({ "System", "You cannot DM yourself." });
                    }
                    else if (!draft.empty())
                    {
                        client.SendDM(who, draft);

                        history.push_back({ "Me", draft });


                        draft.clear();
                    }
                }

            }

            ImGui::End();
        }

        // Rendering
        ImGui::Render();
        const float clear_color_with_alpha[4] = { clear_color.x * clear_color.w, clear_color.y * clear_color.w, clear_color.z * clear_color.w, clear_color.w };
        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
        g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clear_color_with_alpha);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

        // Present
        HRESULT hr = g_pSwapChain->Present(1, 0);   // Present with vsync
        //HRESULT hr = g_pSwapChain->Present(0, 0); // Present without vsync
        g_SwapChainOccluded = (hr == DXGI_STATUS_OCCLUDED);
    }

    // Cleanup
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();

    CleanupDeviceD3D();
    ::DestroyWindow(hwnd);
    ::UnregisterClassW(wc.lpszClassName, wc.hInstance);

    return 0;
}

// Helper functions

bool CreateDeviceD3D(HWND hWnd)
{
    // Setup swap chain
    // This is a basic setup. Optimally could use e.g. DXGI_SWAP_EFFECT_FLIP_DISCARD and handle fullscreen mode differently. See #8979 for suggestions.
    DXGI_SWAP_CHAIN_DESC sd;
    ZeroMemory(&sd, sizeof(sd));
    sd.BufferCount = 2;
    sd.BufferDesc.Width = 0;
    sd.BufferDesc.Height = 0;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hWnd;
    sd.SampleDesc.Count = 1;
    sd.SampleDesc.Quality = 0;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    UINT createDeviceFlags = 0;
    //createDeviceFlags |= D3D11_CREATE_DEVICE_DEBUG;
    D3D_FEATURE_LEVEL featureLevel;
    const D3D_FEATURE_LEVEL featureLevelArray[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0, };
    HRESULT res = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, createDeviceFlags, featureLevelArray, 2, D3D11_SDK_VERSION, &sd, &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
    if (res == DXGI_ERROR_UNSUPPORTED) // Try high-performance WARP software driver if hardware is not available.
        res = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, createDeviceFlags, featureLevelArray, 2, D3D11_SDK_VERSION, &sd, &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
    if (res != S_OK)
        return false;

    CreateRenderTarget();
    return true;
}

void CleanupDeviceD3D()
{
    CleanupRenderTarget();
    if (g_pSwapChain) { g_pSwapChain->Release(); g_pSwapChain = nullptr; }
    if (g_pd3dDeviceContext) { g_pd3dDeviceContext->Release(); g_pd3dDeviceContext = nullptr; }
    if (g_pd3dDevice) { g_pd3dDevice->Release(); g_pd3dDevice = nullptr; }
}

void CreateRenderTarget()
{
    ID3D11Texture2D* pBackBuffer;
    g_pSwapChain->GetBuffer(0, IID_PPV_ARGS(&pBackBuffer));
    g_pd3dDevice->CreateRenderTargetView(pBackBuffer, nullptr, &g_mainRenderTargetView);
    pBackBuffer->Release();
}

void CleanupRenderTarget()
{
    if (g_mainRenderTargetView) { g_mainRenderTargetView->Release(); g_mainRenderTargetView = nullptr; }
}

// Forward declare message handler from imgui_impl_win32.cpp
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

// Win32 message handler
// You can read the io.WantCaptureMouse, io.WantCaptureKeyboard flags to tell if dear imgui wants to use your inputs.
// - When io.WantCaptureMouse is true, do not dispatch mouse input data to your main application, or clear/overwrite your copy of the mouse data.
// - When io.WantCaptureKeyboard is true, do not dispatch keyboard input data to your main application, or clear/overwrite your copy of the keyboard data.
// Generally you may always pass all inputs to dear imgui, and hide them from your application based on those two flags.
LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam))
        return true;

    switch (msg)
    {
    case WM_SIZE:
        if (wParam == SIZE_MINIMIZED)
            return 0;
        g_ResizeWidth = (UINT)LOWORD(lParam); // Queue resize
        g_ResizeHeight = (UINT)HIWORD(lParam);
        return 0;
    case WM_SYSCOMMAND:
        if ((wParam & 0xfff0) == SC_KEYMENU) // Disable ALT application menu
            return 0;
        break;
    case WM_DESTROY:
        ::PostQuitMessage(0);
        return 0;
    }
    return ::DefWindowProcW(hWnd, msg, wParam, lParam);
}

