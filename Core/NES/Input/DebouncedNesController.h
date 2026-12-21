#pragma once
#include "pch.h"
#include <chrono>
#include "NES/Input/NesController.h"
#include "Shared/EmuSettings.h"
#include "Shared/KeyManager.h"

class DebouncedNesController : public NesController
{
private:
	static constexpr auto PollInterval = std::chrono::milliseconds(1);
	static constexpr auto MinStateDuration = std::chrono::milliseconds(17);

	uint8_t _turboSpeed = 0;
	atomic<uint16_t> _debouncedButtons = 0;
	atomic<uint16_t> _debouncedTurboButtons = 0;
	atomic<bool> _stopPolling = false;
	thread _pollThread;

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
		auto now = std::chrono::steady_clock::now();
		auto nextAllowedUpdate = now;
		std::pair<uint16_t, uint16_t> lastRawState = { 0, 0 };
		deque<std::pair<uint16_t, uint16_t>> pendingStates;

		while(!_stopPolling.load(std::memory_order_relaxed)) {
			std::pair<uint16_t, uint16_t> rawState = PollRawInput();
			if(rawState != lastRawState) {
				pendingStates.push_back(rawState);
				lastRawState = rawState;
			}

			now = std::chrono::steady_clock::now();
			if(!pendingStates.empty() && now >= nextAllowedUpdate) {
				std::pair<uint16_t, uint16_t> nextState = pendingStates.front();
				pendingStates.pop_front();

				_debouncedButtons.store(nextState.first, std::memory_order_relaxed);
				_debouncedTurboButtons.store(nextState.second, std::memory_order_relaxed);
				nextAllowedUpdate = now + MinStateDuration;
			}

			std::this_thread::sleep_for(PollInterval);
		}
	}

protected:
	void InternalSetStateFromInput() override
	{
		uint16_t buttons = _debouncedButtons.load(std::memory_order_relaxed);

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
			uint16_t turboButtons = _debouncedTurboButtons.load(std::memory_order_relaxed);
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
