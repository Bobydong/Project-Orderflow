#include "viewer/order_book_chart.hpp"
#include "viewer/pressure_display.hpp"
#include "viewer/pressure_history_chart.hpp"
#include "viewer/order_flow_display.hpp"
#include "replay/replay_clock.hpp"
#include "replay/replay_worker.hpp"

#include <imgui.h>
#include <implot.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl2.h>
#include <GLFW/glfw3.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
struct Options {
    std::string path = "data/S101819-v50.txt";
    std::string start = "09:30:00";
    double speed = 100;
    unsigned frames = 0; // Nonzero is useful for automated graphics smoke tests.
    bool hidden = false, help = false;
    std::string screenshot;
};

Options parse_options(int argc, char** argv) {
    Options result;
    bool path_set = false;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help") result.help = true;
        else if (arg == "--hidden") result.hidden = true;
        else if (arg == "--speed" || arg == "--start" || arg == "--frames" || arg == "--screenshot") {
            if (++i >= argc) throw std::invalid_argument("Missing value for " + arg);
            const std::string value = argv[i];
            if (arg == "--start") {
                std::uint64_t parsed;
                if (!parse_market_time(value,parsed)) throw std::invalid_argument("Start must be HH:MM:SS");
                result.start = value;
            } else if (arg == "--speed") {
                std::size_t end;
                result.speed = std::stod(value,&end);
                if (end != value.size() || !valid_replay_speed(result.speed)) throw std::invalid_argument("Invalid speed");
            } else if (arg == "--frames") {
                auto parsed = std::from_chars(value.data(),value.data()+value.size(),result.frames);
                if (parsed.ec != std::errc{} || parsed.ptr != value.data()+value.size() || result.frames == 0)
                    throw std::invalid_argument("Frames must be a positive integer");
            } else {
                if (std::filesystem::path(value).extension() != ".bmp") throw std::invalid_argument("Screenshot must end in .bmp");
                result.screenshot = value;
            }
        } else if (arg.starts_with('-')) throw std::invalid_argument("Unknown option: " + arg);
        else if (path_set) throw std::invalid_argument("Specify one input file");
        else { result.path = arg; path_set = true; }
    }
    if (result.hidden && result.frames == 0) throw std::invalid_argument("--hidden requires --frames");
    if (!result.screenshot.empty() && result.frames == 0) throw std::invalid_argument("--screenshot requires --frames");
    return result;
}

struct Gui {
    GLFWwindow* window = nullptr;
    bool glfw = false, imgui = false, implot = false, platform = false, renderer = false;
    explicit Gui(bool hidden) {
      try {
        glfwSetErrorCallback([](int code,const char* text) { std::cerr << "GLFW " << code << ": " << text << '\n'; });
        if (!glfwInit()) throw std::runtime_error("GLFW initialization failed");
        glfw = true;
        glfwWindowHint(GLFW_VISIBLE,hidden ? GLFW_FALSE : GLFW_TRUE);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR,2);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR,1);
        int width = 1400, height = 900;
        if (auto* monitor = glfwGetPrimaryMonitor()) {
            if (const auto* mode = glfwGetVideoMode(monitor)) {
                width = std::clamp(mode->width-80,960,1400);
                height = std::clamp(mode->height-100,600,900);
            }
        }
        window = glfwCreateWindow(width,height,"NVDA | Order-book replay",nullptr,nullptr);
        if (!window) {
            // The legacy renderer also works on Windows' basic OpenGL implementation.
            glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR,1);
            glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR,1);
            window = glfwCreateWindow(width,height,"NVDA | Order-book replay",nullptr,nullptr);
        }
        if (!window) { glfwTerminate(); glfw = false; throw std::runtime_error("Cannot create an OpenGL window"); }
        glfwMakeContextCurrent(window);
        glfwSwapInterval(1);
        IMGUI_CHECKVERSION();
        ImGui::CreateContext(); imgui = true;
        ImPlot::CreateContext(); implot = true;
        ImGui::GetIO().IniFilename = nullptr;
        ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        ImGui::StyleColorsDark();
        auto& style = ImGui::GetStyle();
        style.WindowRounding = 0; style.FrameRounding = 5; style.GrabRounding = 5;
        style.WindowPadding = ImVec2(16,16); style.ItemSpacing = ImVec2(10,10);
        style.Colors[ImGuiCol_WindowBg] = ImVec4(0.035f,0.05f,0.08f,1);
        style.Colors[ImGuiCol_ChildBg] = ImVec4(0.05f,0.07f,0.10f,1);
        style.Colors[ImGuiCol_FrameBg] = ImVec4(0.09f,0.13f,0.18f,1);
        style.Colors[ImGuiCol_Button] = ImVec4(0.10f,0.23f,0.31f,1);
        style.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.13f,0.34f,0.43f,1);
        style.Colors[ImGuiCol_Text] = ImVec4(0.88f,0.93f,0.97f,1);
        ImPlot::GetStyle().Colors[ImPlotCol_PlotBg] = ImVec4(0.025f,0.04f,0.065f,1);
        platform = ImGui_ImplGlfw_InitForOpenGL(window,true);
        renderer = ImGui_ImplOpenGL2_Init();
        if (!platform || !renderer) throw std::runtime_error("GUI backend initialization failed");
      } catch (...) {
        cleanup();
        throw;
      }
    }
    ~Gui() { cleanup(); }
    void cleanup() {
        if (renderer) ImGui_ImplOpenGL2_Shutdown();
        if (platform) ImGui_ImplGlfw_Shutdown();
        if (implot) ImPlot::DestroyContext();
        if (imgui) ImGui::DestroyContext();
        if (window) glfwDestroyWindow(window);
        if (glfw) glfwTerminate();
    }
};

std::string time_text(std::uint64_t ns) {
    const auto seconds = ns / 1000000000ULL;
    std::ostringstream out;
    out << std::setfill('0') << std::setw(2) << seconds/3600 << ':' << std::setw(2) << seconds/60%60
        << ':' << std::setw(2) << seconds%60 << '.' << std::setw(9) << ns%1000000000ULL;
    return out.str();
}

void capture_bmp(const std::string& path, int width, int height) {
    if (width <= 0 || height <= 0) throw std::runtime_error("Invalid screenshot size");
    std::vector<unsigned char> rgb(static_cast<std::size_t>(width)*height*3);
    glPixelStorei(GL_PACK_ALIGNMENT,1);
    glReadBuffer(GL_BACK);
    glReadPixels(0,0,width,height,GL_RGB,GL_UNSIGNED_BYTE,rgb.data());
    const auto row_bytes = (static_cast<std::uint32_t>(width)*3+3)&~3u;
    const auto image_bytes = row_bytes*static_cast<std::uint32_t>(height);
    std::ofstream out(path,std::ios::binary);
    auto put = [&](std::uint32_t value,unsigned bytes) {
        for (unsigned i=0;i<bytes;++i) out.put(static_cast<char>(value>>(i*8)));
    };
    out.write("BM",2); put(54+image_bytes,4); put(0,4); put(54,4); put(40,4);
    put(width,4); put(height,4); put(1,2); put(24,2); put(0,4); put(image_bytes,4);
    put(0,4); put(0,4); put(0,4); put(0,4);
    for (int y=0;y<height;++y) {
        for (int x=0;x<width;++x) {
            const auto index=(static_cast<std::size_t>(y)*width+x)*3;
            out.put(static_cast<char>(rgb[index+2])); out.put(static_cast<char>(rgb[index+1])); out.put(static_cast<char>(rgb[index]));
        }
        for (unsigned padding=width*3;padding<row_bytes;++padding) out.put(0);
    }
    if (!out) throw std::runtime_error("Screenshot write failed");
}
}

int main(int argc, char** argv) {
    try {
        const auto options = parse_options(argc,argv);
        if (options.help) {
            std::cout << "Usage: itch_viewer [file] [--speed N] [--start HH:MM:SS]\n"
                      << "Graphics checks: --hidden --frames N --screenshot output.bmp\n";
            return 0;
        }
        Gui gui(options.hidden);
        std::array<char,2048> path{};
        std::array<char,16> start_time{};
        std::snprintf(path.data(),path.size(),"%s",options.path.c_str());
        std::snprintf(start_time.data(),start_time.size(),"%s",options.start.c_str());
        double selected_speed = options.speed;
        bool selected_paused = false;
        std::string input_error;
        std::unique_ptr<ReplayWorker> worker;
        std::shared_ptr<const WorkerSnapshot> current = std::make_shared<WorkerSnapshot>();
        OrderBookChart chart;
        PressureHistoryChart pressure_history;
        std::uint64_t displayed_snapshots = 0, last_generation = 0;
        auto load = [&] {
            std::uint64_t start;
            if (!parse_market_time(start_time.data(),start)) { input_error = "Start must be HH:MM:SS"; return; }
            input_error.clear();
            worker.reset(); // Requests stop and joins before the next producer starts.
            worker = std::make_unique<ReplayWorker>(ReplaySettings{path.data(),selected_speed,start,10});
            current = std::make_shared<WorkerSnapshot>();
            chart.reset(); displayed_snapshots = 0; last_generation = 0; selected_paused = false;
            pressure_history.reset();
            worker->start();
        };
        if (std::filesystem::exists(options.path)) load();

        unsigned frames = 0;
        while (!glfwWindowShouldClose(gui.window)) {
            glfwPollEvents();
            if (worker) {
                current = worker->latest();
                if (current->generation != last_generation) {
                    last_generation = current->generation;
                    ++displayed_snapshots;
                    pressure_history.observe(*current);
                }
            }
            ImGui_ImplOpenGL2_NewFrame(); ImGui_ImplGlfw_NewFrame(); ImGui::NewFrame();
            if (!ImGui::GetIO().WantTextInput) {
                if (ImGui::IsKeyPressed(ImGuiKey_Escape)) glfwSetWindowShouldClose(gui.window,GLFW_TRUE);
                if (worker && ImGui::IsKeyPressed(ImGuiKey_Space)) {
                    selected_paused = !selected_paused; worker->set_paused(selected_paused);
                }
            }
            const auto* viewport = ImGui::GetMainViewport();
            ImGui::SetNextWindowPos(viewport->Pos); ImGui::SetNextWindowSize(viewport->Size);
            ImGui::Begin("NVDA replay",nullptr,ImGuiWindowFlags_NoDecoration|ImGuiWindowFlags_NoMove|
                         ImGuiWindowFlags_NoResize|ImGuiWindowFlags_NoSavedSettings);
            ImGui::BeginChild("controls",ImVec2(310,0),true);
            ImGui::TextColored(ImVec4(0.2f,0.88f,0.65f,1),"NVDA / HISTORICAL REPLAY");
            ImGui::Separator();
            ImGui::TextUnformatted("Uncompressed ITCH file");
            ImGui::SetNextItemWidth(-1); ImGui::InputText("##path",path.data(),path.size());
            ImGui::TextUnformatted("Paced playback begins at");
            ImGui::SetNextItemWidth(-1); ImGui::InputText("##start",start_time.data(),start_time.size());
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
            ImGui::TextWrapped("Earlier events rebuild the book at full speed.");
            ImGui::PopStyleColor();
            if (ImGui::Button("Load / Restart",ImVec2(-1,32))) load();
            if (!input_error.empty()) ImGui::TextWrapped("%s",input_error.c_str());
            ImGui::Spacing();
            ImGui::TextUnformatted("PLAYBACK");
            const bool finished = current->state == ReplayState::complete || current->state == ReplayState::stopped || current->state == ReplayState::error;
            ImGui::BeginDisabled(!worker || finished);
            if (ImGui::Button(selected_paused ? "Resume" : "Pause",ImVec2(130,30))) {
                selected_paused = !selected_paused; worker->set_paused(selected_paused);
            }
            ImGui::SameLine();
            if (ImGui::Button("Stop",ImVec2(130,30))) worker->request_stop();
            ImGui::EndDisabled();
            float multiplier = selected_speed == 0 ? 100.0f : static_cast<float>(selected_speed);
            ImGui::SetNextItemWidth(-1);
            if (ImGui::SliderFloat("##speed",&multiplier,0.01f,1000.0f,"%.2fx",ImGuiSliderFlags_Logarithmic)) {
                selected_speed = multiplier; if (worker) worker->set_speed(selected_speed);
            }
            if (ImGui::Button("Fast (unpaced)",ImVec2(-1,28))) {
                selected_speed = 0; if (worker) worker->set_speed(0);
            }
            if (selected_speed == 0) ImGui::TextDisabled("Selected speed: FAST");
            ImGui::TextDisabled("Space: pause/resume | Esc: close");
            ImGui::Separator();
            const bool failure = current->state == ReplayState::error;
            ImGui::TextColored(failure ? ImVec4(1,0.4f,0.4f,1) : ImVec4(0.3f,0.85f,0.7f,1),"%s",replay_state_name(current->state));
            ImGui::Text("Replay time: %s",time_text(current->timestamp_ns).c_str());
            ImGui::Text("Records: %llu",static_cast<unsigned long long>(current->records));
            const auto fraction = current->file_bytes ? std::min(1.0,static_cast<double>(current->bytes)/current->file_bytes) : 0;
            ImGui::ProgressBar(static_cast<float>(fraction),ImVec2(-1,18));
            ImGui::Text("Elapsed: %.1fs",current->elapsed_seconds);
            ImGui::Text("Active orders: %llu",static_cast<unsigned long long>(current->book.active_orders));
            ImGui::Text("Price levels: %llu bid / %llu ask",static_cast<unsigned long long>(current->book.bid_levels),
                        static_cast<unsigned long long>(current->book.ask_levels));
            ImGui::Text("Published snapshots: %llu",static_cast<unsigned long long>(current->generation));
            ImGui::Text("Displayed snapshots: %llu",static_cast<unsigned long long>(displayed_snapshots));
            draw_order_flow(current->order_flow);
            if (!current->error.empty()) { ImGui::Separator(); ImGui::TextWrapped("%s",current->error.c_str()); }
            ImGui::EndChild();
            ImGui::SameLine();
            ImGui::BeginChild("depth",ImVec2(0,0),false);
            ImGui::TextUnformatted("NVDA DISPLAYED ORDER BOOK");
            if (ImGui::BeginTable("quotes",3,ImGuiTableFlags_SizingStretchSame)) {
                ImGui::TableNextColumn();
                ImGui::TextColored(ImVec4(0.2f,0.9f,0.6f,1),"BEST BID");
                if (!current->book.bids.empty()) ImGui::Text("%.4f  /  %llu shares",current->book.bids[0].price/10000.0,
                    static_cast<unsigned long long>(current->book.bids[0].shares));
                else ImGui::TextDisabled("--");
                ImGui::TableNextColumn();
                ImGui::TextColored(ImVec4(1,0.4f,0.5f,1),"BEST ASK");
                if (!current->book.asks.empty()) ImGui::Text("%.4f  /  %llu shares",current->book.asks[0].price/10000.0,
                    static_cast<unsigned long long>(current->book.asks[0].shares));
                else ImGui::TextDisabled("--");
                ImGui::TableNextColumn(); ImGui::TextDisabled("SPREAD");
                if (!current->book.bids.empty() && !current->book.asks.empty())
                    ImGui::Text("%.4f",(static_cast<double>(current->book.asks[0].price)-current->book.bids[0].price)/10000.0);
                else ImGui::TextDisabled("--");
                ImGui::EndTable();
            }
            ImGui::Separator();
            draw_order_book_pressure(current->book);
            ImGui::Separator();
            pressure_history.draw();
            ImGui::Separator();
            chart.draw(*current);
            ImGui::EndChild();
            ImGui::End();
            ImGui::Render();
            int width,height; glfwGetFramebufferSize(gui.window,&width,&height);
            glViewport(0,0,width,height); glClearColor(0.025f,0.04f,0.065f,1); glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL2_RenderDrawData(ImGui::GetDrawData());
            ++frames;
            if (options.frames && frames >= options.frames && !options.screenshot.empty()) capture_bmp(options.screenshot,width,height);
            glfwSwapBuffers(gui.window);
            if (options.frames && frames >= options.frames) break;
        }
        worker.reset(); // Join the producer before destroying the graphics context.
        if (options.frames) {
            std::cout << "Viewer frames: " << frames << "\nRecords: " << current->records
                      << "\nLevels: " << current->book.bid_levels << '/' << current->book.ask_levels
                      << "\nState: " << replay_state_name(current->state) << '\n';
            if (current->state == ReplayState::error) return 1;
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Viewer error: " << error.what() << '\n';
        return 1;
    }
}
