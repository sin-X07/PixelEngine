#include "InputManager.hpp"

void InputManager::ResetPerFrameActions() {
    pressed_.fill(false);
    released_.fill(false);
    helpRequested = false;
}

void InputManager::ProcessEvents(SDL_Renderer* renderer) {
    ResetPerFrameActions();
    int x = 0, y = 0;
    SDL_GetMouseState(&x, &y);
    if (renderer) {
        float lx = 0, ly = 0;
        SDL_RenderWindowToLogical(renderer, x, y, &lx, &ly);
        mouseLogicalX = static_cast<int>(lx);
        mouseLogicalY = static_cast<int>(ly);
    } else { mouseLogicalX = x; mouseLogicalY = y; }
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        if (eventCallback) eventCallback(event);
        if (event.type == SDL_QUIT) quitRequested = true;
        if (event.type == SDL_WINDOWEVENT) {
            if (event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) windowFocused = true;
            if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                windowFocused = false;
                held_.fill(false); pressed_.fill(false); released_.fill(false);
                CancelCapture();
            }
            UpdateTextInput();
        }
        InputBinding input;
        bool down = false;
        if (event.type == SDL_KEYDOWN || event.type == SDL_KEYUP) {
            if (event.key.repeat) continue;
            input = InputBinding(event.key.keysym.scancode);
            down = event.type == SDL_KEYDOWN;
        } else if (event.type == SDL_MOUSEBUTTONDOWN || event.type == SDL_MOUSEBUTTONUP) {
            input = InputBinding::Mouse(event.button.button);
            down = event.type == SDL_MOUSEBUTTONDOWN;
        } else continue;
        if (!input.Valid() || input.device == InputBinding::Device::None) continue;
        if (captureKey || conflictAction >= 0) {
            if (down && (captureKey || input == InputBinding(SDL_SCANCODE_ESCAPE))) capturedInput = input;
            held_.fill(false);
            continue;
        }
        // Widget clicks belong to UI. Other mouse buttons still support global
        // actions such as returning from a menu or toggling fullscreen.
        const bool uiMouse = input.device == InputBinding::Device::Mouse &&
            input.code == SDL_BUTTON_LEFT && !gameplayContext && uiConsumesMouse;
        for (int i = 0; i < GameActionCount; ++i) {
            if (bindings.keys[i] != input) continue;
            if (!down) { released_[i] = held_[i]; held_[i] = false; }
            else if (!uiMouse) { pressed_[i] = !held_[i]; held_[i] = true; }
        }
    }
    helpRequested = WasPressed(GameAction::Help);
}

void InputManager::SetGameplayTextInputSuppressed(bool suppressed) {
    gameplaySuppressesTextInput_ = suppressed;
    UpdateTextInput();
}

void InputManager::UpdateTextInput() {
    if (gameplaySuppressesTextInput_ && windowFocused) {
        if (SDL_IsTextInputActive()) {
            restoreTextInput_ = true;
            SDL_StopTextInput();
        }
    } else if (restoreTextInput_) {
        restoreTextInput_ = false;
        SDL_StartTextInput();
    }
}
