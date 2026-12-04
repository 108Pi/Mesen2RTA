#pragma once
#include "pch.h"
#include "Shared/BaseControlDevice.h"
#include "Shared/Emulator.h"
#include "Shared/EmuSettings.h"
#include "Shared/InputHud.h"
#include "Utilities/Serializer.h"

#include <thread>
#include <mutex>
#include <atomic>
#include <chrono>
#include <unordered_set>


class NesController : public BaseControlDevice
{

public:
	enum Buttons
	{
		Up = 0,
		Down,
		Left,
		Right,
		Start,
		Select,
		B,
		A,
		Microphone,
		TA,
		TB
	};

private:
	bool _microphoneEnabled = false;
	uint32_t _turboSpeed = 0;
	uint8_t _stateBuffer = 0;
	bool turboButtonPressed = false;

	std::thread _inputPollingThread;
	std::atomic<bool> _stopInputPolling{false};

	std::mutex _inputMutex;

	std::unordered_set<Buttons> _pressedInputs;
	std::unordered_set<Buttons> _frameReleasedInputs;
	
protected:
	void Serialize(Serializer& s) override
	{
		BaseControlDevice::Serialize(s);
		SV(_stateBuffer);
		SV(_microphoneEnabled);
	}

	uint8_t GetControllerStateBuffer()
	{
		return _stateBuffer;
	}

	string GetKeyNames() override
	{
		string keys = "UDLRSsBA";
		if(_microphoneEnabled) {
			keys += "M";
		}
		return keys;
	}

void InternalSetStateFromInput() override
{
    std::unordered_set<Buttons> pressedInputs;

    {
        std::lock_guard<std::mutex> lock(_inputMutex);

        pressedInputs = _pressedInputs;

        // A release takes precedence over a subsequent press
        // until this frame has consumed the release.
        for(Buttons button : _frameReleasedInputs) {
            pressedInputs.erase(button);
        }

        // Reset release tracking for the next frame.
        _frameReleasedInputs.clear();
    }

    SetPressedState(Buttons::A, pressedInputs.count(Buttons::A) > 0);
    SetPressedState(Buttons::B, pressedInputs.count(Buttons::B) > 0);
    SetPressedState(Buttons::Start, pressedInputs.count(Buttons::Start) > 0);
    SetPressedState(Buttons::Select, pressedInputs.count(Buttons::Select) > 0);
    SetPressedState(Buttons::Up, pressedInputs.count(Buttons::Up) > 0);
    SetPressedState(Buttons::Down, pressedInputs.count(Buttons::Down) > 0);
    SetPressedState(Buttons::Left, pressedInputs.count(Buttons::Left) > 0);
    SetPressedState(Buttons::Right, pressedInputs.count(Buttons::Right) > 0);

    SetPressedState(Buttons::TA, pressedInputs.count(Buttons::TA) > 0);
    SetPressedState(Buttons::TB, pressedInputs.count(Buttons::TB) > 0);

    SetPressedState(Buttons::Microphone, pressedInputs.count(Buttons::Microphone) > 0);
}


	void StartInputPolling()
{
    _stopInputPolling = false;

    _inputPollingThread = std::thread([this]() {
        using namespace std::chrono;

        auto nextUpdate = steady_clock::now();

        std::unordered_set<Buttons> previousInputs;

        while(!_stopInputPolling) {
            nextUpdate += milliseconds(1);

            std::unordered_set<Buttons> pressedInputs;

            bool turboOn = IsTurboOn(_turboSpeed);

            for(KeyMapping& keyMapping : _keyMappings) {
                auto AddIfPressed = [&](Buttons button, bool pressed) {
                    if(pressed) {
                        pressedInputs.insert(button);
                    }
                };

                AddIfPressed(Buttons::A, keyMapping.A);
                AddIfPressed(Buttons::B, keyMapping.B);
                AddIfPressed(Buttons::Start, keyMapping.Start);
                AddIfPressed(Buttons::Select, keyMapping.Select);
                AddIfPressed(Buttons::Up, keyMapping.Up);
                AddIfPressed(Buttons::Down, keyMapping.Down);
                AddIfPressed(Buttons::Left, keyMapping.Left);
                AddIfPressed(Buttons::Right, keyMapping.Right);

                if(turboOn) {
                    AddIfPressed(Buttons::A, keyMapping.TurboA);
                    AddIfPressed(Buttons::B, keyMapping.TurboB);
                    AddIfPressed(Buttons::TA, keyMapping.TurboA);
                    AddIfPressed(Buttons::TB, keyMapping.TurboB);
                }
				if(_microphoneEnabled && (_emu->GetFrameCount() % 3) == 0) {
                    AddIfPressed(Buttons::Microphone, keyMapping.GenericKey1);
                }
            }

            if(!_emu->GetSettings()->GetNesConfig().AllowInvalidInput) {
                if(pressedInputs.count(Buttons::Up) &&
                   pressedInputs.count(Buttons::Down)) {
                    pressedInputs.erase(Buttons::Up);
                    pressedInputs.erase(Buttons::Down);
                }

                if(pressedInputs.count(Buttons::Left) &&
                   pressedInputs.count(Buttons::Right)) {
                    pressedInputs.erase(Buttons::Left);
                    pressedInputs.erase(Buttons::Right);
                }
            }

            {
                std::lock_guard<std::mutex> lock(_inputMutex);

                // Record buttons that transitioned from pressed to released.
                for(Buttons button : previousInputs) {
                    if(!pressedInputs.count(button)) {
                        _frameReleasedInputs.insert(button);
                    }
                }

                _pressedInputs = pressedInputs;
                previousInputs = std::move(pressedInputs);
            }

            std::this_thread::sleep_until(nextUpdate);
        }
    });
}

	void StopInputPolling()
	{
		_stopInputPolling = true;

		if(_inputPollingThread.joinable()) {
			_inputPollingThread.join();
		}
	}

	void RefreshStateBuffer() override
	{
		_stateBuffer = ToByte();
	}

public:

	NesController(Emulator* emu, ControllerType type, uint8_t port, KeyMappingSet keyMappings) : BaseControlDevice(emu, type, port, keyMappings)
	{
		_turboSpeed = keyMappings.TurboSpeed;
		_microphoneEnabled = port == 1 && type == ControllerType::FamicomControllerP2;
		StartInputPolling();
	}

	~NesController()
	{
		StopInputPolling();
	}

	uint8_t ToByte()
	{
		//"Button status for each controller is returned as an 8-bit report in the following order: A, B, Select, Start, Up, Down, Left, Right."
		return (uint8_t)IsPressed(Buttons::A) |
			((uint8_t)IsPressed(Buttons::B) << 1) |
			((uint8_t)IsPressed(Buttons::Select) << 2) |
			((uint8_t)IsPressed(Buttons::Start) << 3) |
			((uint8_t)IsPressed(Buttons::Up) << 4) |
			((uint8_t)IsPressed(Buttons::Down) << 5) |
			((uint8_t)IsPressed(Buttons::Left) << 6) |
			((uint8_t)IsPressed(Buttons::Right) << 7);
	}

	uint8_t ReadRam(uint16_t addr) override
	{
		uint8_t output = 0;

		if(IsCurrentPort(addr)) {
			StrobeProcessRead();

			output = _stateBuffer & 0x01;
			_stateBuffer >>= 1;

			//"All subsequent reads will return D=1 on an authentic controller but may return D=0 on third party controllers."
			_stateBuffer |= 0x80;
		}

		if(addr == 0x4016 && IsPressed(NesController::Buttons::Microphone)) {
			output |= 0x04;
		}

		return output;
	}

	void WriteRam(uint16_t addr, uint8_t value) override
	{
		StrobeProcessWrite(value);
	}

	void InternalDrawController(InputHud& hud) override
	{
		hud.DrawOutline(38, 13, 25, 6);

		hud.DrawButton(5, 2, 3, 3, IsPressed(Buttons::Up));
		hud.DrawButton(5, 8, 3, 3, IsPressed(Buttons::Down));
		hud.DrawButton(2, 5, 3, 3, IsPressed(Buttons::Left));
		hud.DrawButton(8, 5, 3, 3, IsPressed(Buttons::Right));
		hud.DrawButton(5, 5, 3, 3, false);

		hud.DrawButton(33, 6, 2, 4, IsPressed(Buttons::A), IsPressed(Buttons::TA));
		hud.DrawButton(32, 7, 4, 2, IsPressed(Buttons::A), IsPressed(Buttons::TA));
		hud.DrawButton(28, 6, 2, 4, IsPressed(Buttons::B), IsPressed(Buttons::TB));
		hud.DrawButton(27, 7, 4, 2, IsPressed(Buttons::B), IsPressed(Buttons::TB));

		hud.DrawButton(15, 8, 4, 2, IsPressed(Buttons::Select));
		hud.DrawButton(20, 8, 4, 2, IsPressed(Buttons::Start));

		uint32_t fc = _emu->GetFrameCount() % 100000;
		hud.DrawNumber(fc % 10, 34, 0);
		hud.DrawNumber(fc / 10 % 10, 29, 0);
		hud.DrawNumber(fc / 100 % 10, 24, 0);
		hud.DrawNumber(fc / 1000 % 10, 19, 0);
		hud.DrawNumber(fc / 10000 % 10, 14, 0);
	}

	vector<DeviceButtonName> GetKeyNameAssociations() override
	{
		return {
			{ "a", Buttons::A },
			{ "b", Buttons::B },
			{ "start", Buttons::Start },
			{ "select", Buttons::Select },
			{ "up", Buttons::Up },
			{ "down", Buttons::Down },
			{ "left", Buttons::Left },
			{ "right", Buttons::Right },
		};
	}
};