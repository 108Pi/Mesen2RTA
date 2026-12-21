#pragma once
#include "pch.h"
#include <chrono>
#include <mutex>
#include "NES/Input/NesController.h"
#include "Shared/EmuSettings.h"
#include "Shared/KeyManager.h"

class DebouncedNesController : public NesController
{
private:
	static constexpr auto PollInterval = std::chrono::milliseconds(1);
	static constexpr int StandardButtonCount = 8;
	static constexpr int TurboButtonCount = 2;
	static constexpr uint8_t TurboButtons[TurboButtonCount] = { Buttons::A, Buttons::B };
	static constexpr size_t MaxPendingTransitions = 4;

	uint8_t _turboSpeed = 0;
	atomic<bool> _stopPolling = false;
	thread _pollThread;

	std::mutex _pendingStateLock;
	deque<bool> _pendingButtonStates[StandardButtonCount];
	deque<bool> _pendingTurboStates[TurboButtonCount];
	uint16_t _debouncedButtons = 0;
	uint16_t _debouncedTurboButtons = 0;

	static void QueueTransition(deque<bool>& queue, bool pressed)
	{
		if(queue.size() >= MaxPendingTransitions) {
			//Drop the oldest edge to keep the backlog bounded
			queue.pop_front();
		}
		queue.push_back(pressed);
	}

	std::pair<uint16_t, uint16_t> PollRawInput()
	{
		uint16_t buttons = 0;
		uint16_t turboButtons = 0;

		for(KeyMapping& keyMapping : _keyMappings) {
			if(KeyManager::IsKeyPressed(keyMapping.A)) {
				buttons |= 1 << Buttons::A;
			}
			if(KeyManager::IsKeyPressed(keyMapping.B)) {
				buttons |= 1 << Buttons::B;
			}
			if(KeyManager::IsKeyPressed(keyMapping.Start)) {
				buttons |= 1 << Buttons::Start;
			}
			if(KeyManager::IsKeyPressed(keyMapping.Select)) {
				buttons |= 1 << Buttons::Select;
			}
			if(KeyManager::IsKeyPressed(keyMapping.Up)) {
				buttons |= 1 << Buttons::Up;
			}
			if(KeyManager::IsKeyPressed(keyMapping.Down)) {
				buttons |= 1 << Buttons::Down;
			}
			if(KeyManager::IsKeyPressed(keyMapping.Left)) {
				buttons |= 1 << Buttons::Left;
			}
			if(KeyManager::IsKeyPressed(keyMapping.Right)) {
				buttons |= 1 << Buttons::Right;
			}

			if(KeyManager::IsKeyPressed(keyMapping.TurboA)) {
				turboButtons |= 1 << Buttons::A;
			}
			if(KeyManager::IsKeyPressed(keyMapping.TurboB)) {
				turboButtons |= 1 << Buttons::B;
			}
		}

		return { buttons, turboButtons };
	}

	void InputPollingLoop()
	{
		std::pair<uint16_t, uint16_t> lastRawState = { 0, 0 };

		while(!_stopPolling.load(std::memory_order_relaxed)) {
			std::pair<uint16_t, uint16_t> rawState = PollRawInput();
			if(rawState != lastRawState) {
				auto lock = std::lock_guard<std::mutex>(_pendingStateLock);

				uint16_t changedButtons = rawState.first ^ lastRawState.first;
				for(int i = 0; i < StandardButtonCount; i++) {
					if(changedButtons & (1 << i)) {
						QueueTransition(_pendingButtonStates[i], (rawState.first & (1 << i)) != 0);
					}
				}

				uint16_t changedTurboButtons = rawState.second ^ lastRawState.second;
				for(int i = 0; i < TurboButtonCount; i++) {
					uint8_t button = TurboButtons[i];
					if(changedTurboButtons & (1 << button)) {
						QueueTransition(_pendingTurboStates[i], (rawState.second & (1 << button)) != 0);
					}
				}

				lastRawState = rawState;
			}

			std::this_thread::sleep_for(PollInterval);
		}
	}

protected:
	void InternalSetStateFromInput() override
	{
		uint16_t buttons;
		uint16_t turboButtons;
		{
			auto lock = std::lock_guard<std::mutex>(_pendingStateLock);

			if(!_emu->IsRunAheadFrame()) {
				for(int i = 0; i < StandardButtonCount; i++) {
					if(!_pendingButtonStates[i].empty()) {
						bool pressed = _pendingButtonStates[i].front();
						_pendingButtonStates[i].pop_front();
						_debouncedButtons = pressed ? (_debouncedButtons | (1 << i)) : (_debouncedButtons & ~(1 << i));
					}
				}

				for(int i = 0; i < TurboButtonCount; i++) {
					if(!_pendingTurboStates[i].empty()) {
						bool pressed = _pendingTurboStates[i].front();
						_pendingTurboStates[i].pop_front();
						uint8_t button = TurboButtons[i];
						_debouncedTurboButtons = pressed ? (_debouncedTurboButtons | (1 << button)) : (_debouncedTurboButtons & ~(1 << button));
					}
				}
			}

			buttons = _debouncedButtons;
			turboButtons = _debouncedTurboButtons;
		}

		static constexpr uint8_t standardButtons[] = {
			Buttons::Up, Buttons::Down, Buttons::Left, Buttons::Right,
			Buttons::Start, Buttons::Select, Buttons::B, Buttons::A
		};

		for(uint8_t button : standardButtons) {
			if(buttons & (1 << button)) {
				SetBit(button);
			}
		}

		if(IsTurboOn(_turboSpeed)) {
			if(turboButtons & (1 << Buttons::A)) {
				SetBit(Buttons::A);
				SetBit(Buttons::TA);
			}
			if(turboButtons & (1 << Buttons::B)) {
				SetBit(Buttons::B);
				SetBit(Buttons::TB);
			}
		}

		if(!_emu->GetSettings()->GetNesConfig().AllowInvalidInput) {
			//If both U+D or L+R are pressed at the same time, act as if neither is pressed
			if(IsPressed(Buttons::Up) && IsPressed(Buttons::Down)) {
				ClearBit(Buttons::Down);
				ClearBit(Buttons::Up);
			}
			if(IsPressed(Buttons::Left) && IsPressed(Buttons::Right)) {
				ClearBit(Buttons::Left);
				ClearBit(Buttons::Right);
			}
		}
	}

public:
	DebouncedNesController(Emulator* emu, ControllerType type, uint8_t port, KeyMappingSet keyMappings) : NesController(emu, type, port, keyMappings)
	{
		_turboSpeed = keyMappings.TurboSpeed;
		StartInputPolling();
	}

	~DebouncedNesController() override
	{
		StopInputPolling();
	}

	void StartInputPolling()
	{
		if(_pollThread.joinable()) {
			return;
		}

		{
			auto lock = std::lock_guard<std::mutex>(_pendingStateLock);
			for(deque<bool>& queue : _pendingButtonStates) {
				queue.clear();
			}
			for(deque<bool>& queue : _pendingTurboStates) {
				queue.clear();
			}
			_debouncedButtons = 0;
			_debouncedTurboButtons = 0;
		}

		_stopPolling.store(false, std::memory_order_relaxed);
		_pollThread = std::thread([this]() { InputPollingLoop(); });
	}

	void StopInputPolling()
	{
		_stopPolling.store(true, std::memory_order_relaxed);
		if(_pollThread.joinable()) {
			_pollThread.join();
		}
	}
};
