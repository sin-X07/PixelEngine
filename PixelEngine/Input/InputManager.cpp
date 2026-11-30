#include "InputManager.hpp"
#include <algorithm>

void InputManager::ResetPerFrameActions() {
    wheelSteps_ = 0;
    if (!gameplayContext) wheelRemainder_ = 0.0f;
    pressed_.fill(false);
    released_.fill(false);
    helpRequested = false;
    netDiagRequested = false;
    chatAllRequested = false;
    chatTeamRequested = false;
    tacticalPingKindRequested = -1;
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
        const bool capturedKeyEvent = captureAction >= 0 &&
            (event.type == SDL_KEYDOWN || event.type == SDL_TEXTINPUT || event.type == SDL_TEXTEDITING);
        if (eventCallback && !capturedKeyEvent) eventCallback(event);
        if (event.type == SDL_QUIT) quitRequested = true;
        if (event.type == SDL_WINDOWEVENT) {
            if (event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) windowFocused = true;
            if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                windowFocused = false;
                held_.fill(false); pressed_.fill(false); released_.fill(false);
                wheelSteps_ = 0;
                wheelRemainder_ = 0.0f;
                CancelCapture();
            }
            UpdateTextInput();
        }
        if (event.type == SDL_MOUSEWHEEL) {
            if (gameplayContext && windowFocused && !captureKey && conflictAction < 0) {
                const float delta = event.wheel.preciseY != 0.0f ? event.wheel.preciseY : event.wheel.y;
                wheelRemainder_ += (event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? delta : -delta);
                const int steps = static_cast<int>(wheelRemainder_);
                wheelRemainder_ -= steps;
                wheelSteps_ = std::clamp(wheelSteps_ + steps, -32, 32);
            }
            continue;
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
            if (down && capturedInput.device == InputBinding::Device::None &&
                (captureKey || input == InputBinding(SDL_SCANCODE_ESCAPE))) capturedInput = input;
            held_.fill(false);
            continue;
        }
        if (down && input == InputBinding(SDL_SCANCODE_F3)) {
            netDiagRequested = true;
        }
        if (down && gameplayContext && bindings.Conflict(input, -1) < 0) {
            if (input == InputBinding(SDL_SCANCODE_Y)) chatAllRequested = true;
            else if (input == InputBinding(SDL_SCANCODE_U)) chatTeamRequested = true;
            else if (input == InputBinding::Mouse(SDL_BUTTON_MIDDLE) ||
                     input == InputBinding(SDL_SCANCODE_Z)) tacticalPingKindRequested = 0;
            else if (input == InputBinding(SDL_SCANCODE_X)) tacticalPingKindRequested = 1;
            else if (input == InputBinding(SDL_SCANCODE_C)) tacticalPingKindRequested = 2;
            else if (input == InputBinding(SDL_SCANCODE_V)) tacticalPingKindRequested = 3;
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

void InputManager::BeginCapture(int action) {
    captureAction = action;
    captureKey = true;
    capturedInput = {};
    held_.fill(false);
    UpdateTextInput();
}

void InputManager::CancelCapture() {
    const bool wasCapturing = captureAction >= 0;
    captureKey = false;
    captureAction = conflictAction = -1;
    capturedInput = {};
    pendingInput = {};
    if (wasCapturing) UpdateTextInput();
}

void InputManager::SetGameplayTextInputSuppressed(bool suppressed) {
    gameplaySuppressesTextInput_ = suppressed;
    UpdateTextInput();
}

void InputManager::UpdateTextInput() {
    if ((gameplaySuppressesTextInput_ || captureAction >= 0) && windowFocused) {
        if (SDL_IsTextInputActive()) {
            restoreTextInput_ = true;
            SDL_StopTextInput();
        }
    } else if (restoreTextInput_) {
        restoreTextInput_ = false;
        SDL_StartTextInput();
    }
}
