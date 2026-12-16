// POS desktop shell: SDL2 + OpenGL3 + Dear ImGui.
// All transactional behaviour lives in src/db and src/core; this file only
// owns path resolution, the window/GL lifecycle and the frame loop.
#include <SDL.h>
#include <SDL_opengl.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl2.h>

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <memory>
#include <string>

#include "core/Paths.h"
#include "db/DatabaseManager.h"
#include "db/Migration.h"
#include "ui/App.h"
#include "ui/ui_common.h"

int main(int, char**) {
    // ------------------------------------------------------------------
    // 1. Resolve runtime paths and open the database before any window or
    //    GL work, so failures are reported as plain messages instead of
    //    exceptions thrown from inside the render loop.
    // ------------------------------------------------------------------
    const std::string schema_path = pos::core::schema_file_path();
    const std::string db_path     = pos::core::database_file_path();

    std::printf("POS: database = %s\n", db_path.c_str());
    if (schema_path.empty()) {
        std::fprintf(stderr,
                     "Fatal: schema.sql not found.\n"
                     "       Set POS_SCHEMA_PATH=<path to schema.sql>, or run the app\n"
                     "       from the project root (the build also copies schema.sql next\n"
                     "       to pos_app.exe).\n");
        return 1;
    }
    std::printf("POS: schema   = %s\n", schema_path.c_str());

    std::unique_ptr<pos::db::DatabaseManager> db;
    const auto open_database = [&]() -> bool {
        try {
            db = std::make_unique<pos::db::DatabaseManager>(db_path);
            db->applySchemaFile(schema_path);   // base schema, idempotent

            // Versioned migrations: safe to run on every startup, no-op when the
            // database is already at the current schema version.
            pos::db::Migrator migrator(*db);
            const int schema_version = migrator.apply_pending();
            std::printf("POS: schema version = %d\n", schema_version);
            db.reset();   // checkpoint WAL and release the lock
            return true;
        } catch (const std::exception& ex) {
            std::fprintf(stderr, "Fatal: %s\n", ex.what());
            db.reset();
            return false;
        }
    };
    if (!open_database()) return 1;
    std::fflush(stdout);   // startup lines must survive a kill during the frame loop
    // Re-open for the session: migrations have been applied, so this is a
    // plain open of an up-to-date database.
    try {
        db = std::make_unique<pos::db::DatabaseManager>(db_path);
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "Fatal: %s\n", ex.what());
        return 1;
    }

    // ------------------------------------------------------------------
    // 2. SDL / OpenGL / ImGui lifecycle
    // ------------------------------------------------------------------
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

    SDL_Window* window = SDL_CreateWindow(
        "POS System", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        1280, 800, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
    if (!window) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }

    SDL_GLContext gl = SDL_GL_CreateContext(window);
    if (!gl) {
        std::fprintf(stderr, "SDL_GL_CreateContext failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    if (SDL_GL_MakeCurrent(window, gl) != 0) {
        std::fprintf(stderr, "SDL_GL_MakeCurrent failed: %s\n", SDL_GetError());
        SDL_GL_DeleteContext(gl);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    SDL_GL_SetSwapInterval(1);

    // Stage 25-1: one DPI scale for the whole UI, applied ONCE at init.
    // - When SDL already reports a HiDPI framebuffer (drawable > logical
    //   window size), the OS/SDL has scaled the window: fonts in logical units
    //   are already physically right, so our own scale is 1.0 (no double scale).
    // - Otherwise (DPI-unaware window: drawable == logical), scale by the
    //   monitor DPI / 96 (e.g. 150% on a 1440p panel => 1.5): fonts are loaded
    //   at base*scale and style.ScaleAllSizes(scale) scales all spacing.
    // io.DisplaySize stays the logical window size; the GL viewport is the
    // drawable size (frame loop below). POS_DPI_SCALE env overrides for testing.
    float dpi_scale = 1.0f;
    {
        int ww = 0, wh = 0, dw = 0, dh = 0;
        SDL_GetWindowSize(window, &ww, &wh);
        SDL_GL_GetDrawableSize(window, &dw, &dh);
        const bool sdL_hidpi = (dw > ww || dh > wh);
        float ddpi = 0.0f, hdpi = 0.0f, vdpi = 0.0f;
        if (!sdL_hidpi &&
            SDL_GetDisplayDPI(SDL_GetWindowDisplayIndex(window), &ddpi, &hdpi, &vdpi) == 0 &&
            ddpi > 0.0f) {
            dpi_scale = ddpi / 96.0f;
        }
        if (dpi_scale < 1.0f) dpi_scale = 1.0f;
        if (dpi_scale > 2.0f) dpi_scale = 2.0f;
        if (const char* env = std::getenv("POS_DPI_SCALE")) {
            const float v = static_cast<float>(std::atof(env));
            if (v >= 1.0f && v <= 2.0f) dpi_scale = v;
        }
        std::printf("POS: dpi_scale = %.2f (window %dx%d, drawable %dx%d, hidpi=%d)\n",
                    dpi_scale, ww, wh, dw, dh, sdL_hidpi ? 1 : 0);
        std::fflush(stdout);
    }
    pos::ui::ui::set_dpi_scale(dpi_scale);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    pos::ui::ui::apply_theme();   // light tokens + font candidate list (with fallback)
    pos::ui::ui::verify_fonts();  // startup self-check: cached ImFont* belong to this context

    if (!ImGui_ImplSDL2_InitForOpenGL(window, gl)) {
        std::fprintf(stderr, "ImGui_ImplSDL2_InitForOpenGL failed\n");
        pos::ui::ui::shutdown_theme();   // clear ImFont* before DestroyContext
        ImGui::DestroyContext();
        SDL_GL_DeleteContext(gl);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    if (!ImGui_ImplOpenGL3_Init("#version 130")) {
        std::fprintf(stderr, "ImGui_ImplOpenGL3_Init failed\n");
        ImGui_ImplSDL2_Shutdown();
        pos::ui::ui::shutdown_theme();   // clear ImFont* before DestroyContext
        ImGui::DestroyContext();
        SDL_GL_DeleteContext(gl);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }

    // ------------------------------------------------------------------
    // 3. Frame loop
    // ------------------------------------------------------------------
    int exit_code = 0;
    try {
        pos::ui::App app(*db);

        // Stage 22-1: the window is created SDL_WINDOW_RESIZABLE and there is no
        // SDL_SetWindowSize clamp or minimum — the shell reflows the rail + page
        // to whatever viewport ImGui reports. Each frame the drawable size is
        // read from SDL_GL_GetDrawableSize and pushed into io.DisplaySize so
        // ImGui::NewFrame lays out to the resized window (on HiDPI the logical
        // size = drawable / framebuffer scale, handled by the SDL2 backend).
        bool running = true;
        while (running) {
            SDL_Event e;
            while (SDL_PollEvent(&e)) {
                ImGui_ImplSDL2_ProcessEvent(&e);
                if (e.type == SDL_QUIT) {
                    running = false;
                } else {
                    app.handle_event(e);
                }
            }

            int drawable_w = 0, drawable_h = 0;
            SDL_GL_GetDrawableSize(window, &drawable_w, &drawable_h);
            if (drawable_w > 0 && drawable_h > 0) {
                ImGuiIO& frame_io = ImGui::GetIO();
                const float sx = frame_io.DisplayFramebufferScale.x > 0.0f
                                     ? frame_io.DisplayFramebufferScale.x : 1.0f;
                const float sy = frame_io.DisplayFramebufferScale.y > 0.0f
                                     ? frame_io.DisplayFramebufferScale.y : 1.0f;
                frame_io.DisplaySize = ImVec2(static_cast<float>(drawable_w) / sx,
                                              static_cast<float>(drawable_h) / sy);
            }

            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplSDL2_NewFrame();
            ImGui::NewFrame();

            app.draw();

            ImGui::Render();

            glViewport(0, 0, drawable_w, drawable_h);
            // Stage 21: light canvas token (deliberate override of MASTER.md #020617).
            const ImVec4 clear = pos::ui::ui::tok::bg;
            glClearColor(clear.x, clear.y, clear.z, clear.w);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            SDL_GL_SwapWindow(window);
        }
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "Fatal: %s\n", ex.what());
        exit_code = 1;
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    pos::ui::ui::shutdown_theme();   // clear cached ImFont* before DestroyContext
    ImGui::DestroyContext();
    SDL_GL_DeleteContext(gl);
    SDL_DestroyWindow(window);
    SDL_Quit();
    db.reset();
    return exit_code;
}
