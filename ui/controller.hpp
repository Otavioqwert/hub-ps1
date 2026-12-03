#pragma once

#include <QLibrary>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <xinput.h>
#endif

class Controller {
public:
    Controller() {
#ifdef Q_OS_WIN
        library.setFileName("xinput1_4");
        getState = reinterpret_cast<decltype(getState)>(library.resolve("XInputGetState"));
#elif defined(Q_OS_LINUX)
        library.setFileName("libSDL2-2.0.so.0");
        const auto init = function<int (*)(unsigned)>("SDL_InitSubSystem");
        quit = function<decltype(quit)>("SDL_QuitSubSystem");
        count = function<decltype(count)>("SDL_NumJoysticks");
        isController = function<decltype(isController)>("SDL_IsGameController");
        open = function<decltype(open)>("SDL_GameControllerOpen");
        close = function<decltype(close)>("SDL_GameControllerClose");
        attached = function<decltype(attached)>("SDL_GameControllerGetAttached");
        button = function<decltype(button)>("SDL_GameControllerGetButton");
        update = function<decltype(update)>("SDL_GameControllerUpdate");
        ready = init && quit && count && isController && open && close && attached &&
                button && update && init(gameController) == 0;
#endif
    }

    ~Controller() {
#if defined(Q_OS_LINUX)
        if (device) close(device);
        if (ready) quit(gameController);
#endif
    }

    // Retorna somente os botões pressionados desde a leitura anterior.
    unsigned pressed() {
        unsigned current = 0;
#ifdef Q_OS_WIN
        XINPUT_STATE state{};
        if (getState) {
            for (DWORD index = 0; index < XUSER_MAX_COUNT; ++index) {
                if (getState(index, &state) != ERROR_SUCCESS) continue;
                const auto buttons = state.Gamepad.wButtons;
                if (buttons & XINPUT_GAMEPAD_DPAD_LEFT) current |= Left;
                if (buttons & XINPUT_GAMEPAD_DPAD_RIGHT) current |= Right;
                if (buttons & XINPUT_GAMEPAD_A) current |= Confirm;
            }
        }
#elif defined(Q_OS_LINUX)
        if (ready) {
            update();
            if (device && !attached(device)) {
                close(device);
                device = nullptr;
            }
            if (!device) {
                for (int index = 0; index < count() && !device; ++index) {
                    if (isController(index)) device = open(index);
                }
            }
            if (device) {
                if (button(device, 13)) current |= Left;  // SDL_CONTROLLER_BUTTON_DPAD_LEFT
                if (button(device, 14)) current |= Right; // SDL_CONTROLLER_BUTTON_DPAD_RIGHT
                if (button(device, 0)) current |= Confirm;
            }
        }
#endif
        const auto edges = current & ~previous;
        previous = current;
        return edges;
    }

    enum : unsigned { Left = 1, Right = 2, Confirm = 4 };

private:
    QLibrary library;
    unsigned previous = 0;
#ifdef Q_OS_WIN
    DWORD (WINAPI *getState)(DWORD, XINPUT_STATE*) = nullptr;
#elif defined(Q_OS_LINUX)
    template<typename Signature>
    Signature function(const char* name) {
        return reinterpret_cast<Signature>(library.resolve(name));
    }

    static constexpr unsigned gameController = 0x00002000;
    bool ready = false;
    void* device = nullptr;
    void (*quit)(unsigned) = nullptr;
    int (*count)() = nullptr;
    int (*isController)(int) = nullptr;
    void* (*open)(int) = nullptr;
    void (*close)(void*) = nullptr;
    int (*attached)(void*) = nullptr;
    unsigned char (*button)(void*, int) = nullptr;
    void (*update)() = nullptr;
#endif
};
