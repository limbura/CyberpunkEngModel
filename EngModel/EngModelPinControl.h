////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Работа с пинами ввода вывода подключенными к ESP или MCP. Прослойка между другими модулями работающими с пинами и командами изменения их состояний.
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#ifndef EngModelPinControl_h
#define EngModelPinControl_h

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// БИБЛИОТЕКИ //
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#include <Arduino.h>
#include <Wire.h>												// I2C для работы с MCP
#include <MCP23017.h>											// MCP расширитель пинов

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// КЛАСС //
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

class PinControl {

public:

	// Параметры
	struct Config {
        MCP23017::I2CAddress mcpAddr;							// Адрес MCP (задается подключением пинов А0-А2, если все подключены к GND то 0x20)
        uint8_t i2cSda;											// Пин I2C SDA
        uint8_t i2cScl;											// Пин I2C SCL
        uint32_t i2cFreq;										// Частота I2C для работы с MCP
        uint8_t tftResetPin;									// Пин RESET TFT
    };

	// К чему подключен физический пин устройства - ESP32 или MCP расширитель пинов
	enum class Device : uint8_t {
		NONE,
		ESP,
		MCP
	};

	// Подключение пина - устройство к которому он подключен (ESP или MCP) и номер пина на устройстве
	struct Pin {
		Device device;
		uint8_t pin;
	};

	// Конструктор
	explicit PinControl(const Config& config)
	: config(config),
	mcp(
		config.mcpAddr,
    	Wire
	) {}

private:

	using MCP = MCP23017::MCP23017_IO<>;						// Для сокращения длинной записи класса MCP из библиотеки
	Config config;												// Параметры
    MCP mcp;													// MCP расширитель пинов

public:

	////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
	// Инициализация MCP расширителя пинов, при ошибке зависнет в цикле, расчитано на перезапуск вручную или по watchdog
	void mcpInit() {

		// I2C для MPC
		if (!Wire.begin(config.i2cSda, config.i2cScl, config.i2cFreq)) {
			log_e("Ошибка инициализации шины I2C для расширителя пинов MCP.");
			while (true) delay(1000);
		}
		log_d("Инициализация I2C OK.");

		// MCP расширитель пинов
		MCP23017::Status _mcpStatus = mcp.init();
		if (_mcpStatus != MCP23017::Status::Ok) {
			log_e(
				"Ошибка инициализации расширителя пинов MCP: %u",
				static_cast<unsigned int>(_mcpStatus)
			);
			while (true) delay(1000);
		}
		log_d("Инициализация MCP OK.");

	}

	////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
	// Сброс TFT ногой RST подключенной к MCP, при ошибке зависнет в цикле, расчитано на перезапуск вручную или по watchdog
	void tftReset() {
		MCP23017::Status _mcpStatus = mcp.pinDigitalWrite(config.tftResetPin, MCP23017::Output::Low);
		if (_mcpStatus != MCP23017::Status::Ok) {
			log_e(
				"Ошибка MCP: выключение пина RST дисплея: %u",
				static_cast<unsigned int>(_mcpStatus)
			);
			while (true) delay(1000);
		}
		_mcpStatus = mcp.pinMode(config.tftResetPin, MCP23017::Mode::Output);
		if (_mcpStatus != MCP23017::Status::Ok) {
			log_e(
				"Ошибка MCP: переключение пина RST дисплея на Output: %u",
				static_cast<unsigned int>(_mcpStatus)
			);
			while (true) delay(1000);
		}
		delay(100);
		_mcpStatus = mcp.pinDigitalWrite(config.tftResetPin, MCP23017::Output::High);
		if (_mcpStatus != MCP23017::Status::Ok) {
			log_e(
				"Ошибка MCP: включение пина RST дисплея: %u",
				static_cast<unsigned int>(_mcpStatus)
			);
			while (true) delay(1000);
		}
		delay(200);
		log_d("Сброс TFT выполнен.");
	}

	////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
	// Настройка режима одного пина, возвращает TRUE при успехе. 
	// mode соответствует ардуиновским INPUT, INPUT_PULLUP, INPUT_PULLDOWN, OUTPUT, OUTPUT_OPEN_DRAIN. MCP не поддерживает INPUT_PULLDOWN, OUTPUT_OPEN_DRAIN
	bool pinMode(Pin pin, u8_t mode) {
		switch (pin.device) {

			// ESP32
			case Device::ESP: {
				switch (mode) {
					case INPUT:
					case INPUT_PULLUP:
					case INPUT_PULLDOWN:
					case OUTPUT:
					case OUTPUT_OPEN_DRAIN:
						::pinMode(pin.pin, mode); // Вызов глобальной ардуиновской функции а не этой
						return true;
					default:
						log_e("Неподдерживаемый режим ESP GPIO %u: %u", pin.pin, mode);
						return false;
				}
			}

			// MCP23017
			case Device::MCP: {
				using namespace MCP23017;
				Status _status;
				switch (mode) {
					case INPUT:
					case INPUT_PULLUP:
						// Переключение пина в режим входа
						_status = mcp.pinMode(pin.pin, Mode::Input);
						if (_status != Status::Ok) {
							break;
						}
						// Настройка подтяжки
						_status = mcp.pinPullUp(
							pin.pin,
							mode == INPUT_PULLUP ? PullUp::Enable : PullUp::Disable
						);
						break;
					case OUTPUT:
						// Переключение пина в режим выхода
						_status = mcp.pinMode(pin.pin, Mode::Output);
						break;
					default:
						log_e("Неподдерживаемый режим MCP GPIO %u: %u",	pin.pin, mode);
						return false;
				}
				// Проверка результата работы с MCP
				if (_status != Status::Ok) {
					log_e("Ошибка изменения режима MCP GPIO %u: %u", pin.pin, static_cast<unsigned int>(_status));
					return false;
				}
				return true;
			}

			// Неопределённое устройство
			default:
				log_e("Неизвестное устройство GPIO: %u", static_cast<unsigned int>(pin.device));
				return false;
		}
	}

	////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
	// Запись одного пина, возвращает TRUE при успехе
	bool digitalWrite(Pin pin, bool value) {
		switch (pin.device) {

			// ESP32
			case Device::ESP: {
				::digitalWrite(pin.pin, value ? HIGH : LOW);  // Вызов глобальной ардуиновской функции а не этой
				return true;
			}

			// MCP23017
			case Device::MCP: {
				using namespace MCP23017;
				Status _status = mcp.pinDigitalWrite(
					pin.pin,
					value ? Output::High : Output::Low
				);
				if (_status != Status::Ok) {
					log_e("Ошибка записи MCP GPIO %u: %u",
						pin.pin,
						static_cast<unsigned int>(_status));
					return false;
				}
				return true;
			}

			// Неопределённое устройство
			default:
				log_e("Неизвестное устройство GPIO: %u",
					static_cast<unsigned int>(pin.device));
				return false;
		}
	}

	////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
	// Чтение одного пина, возвращает TRUE при успехе, значение пишется в state
	bool digitalRead(Pin pin, bool& state) {
		state = false;
		switch (pin.device) {

			// ESP32
			case Device::ESP: {
				state = ::digitalRead(pin.pin);  // Вызов глобальной ардуиновской функции а не этой
				return true;
			}

			// MCP23017
			case Device::MCP: {
				using namespace MCP23017;
				bool _state = false;
				Status _status = mcp.pinDigitalRead(pin.pin, _state);
				if (_status != Status::Ok) {
					log_e("Ошибка чтения MCP GPIO %u: %u",
						pin.pin,
						static_cast<unsigned int>(_status));
					return false;
				}
				state = _state;
				return true;
			}

			// Неопределённое устройство
			default:
				log_e("Неизвестное устройство GPIO: %u",
					static_cast<unsigned int>(pin.device));
				return false;
		}
	}

	////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
	// Чтение всех пинов MCP одной I2C транзакцией для ускорения, возвращает TRUE при успешном чтении, значения в states
	bool readAllMcp(uint16_t& states) {
		uint16_t _states = 0;
		MCP23017::Status _status = mcp.portsDigitalRead(_states);
		if (_status != MCP23017::Status::Ok) {
			log_e("Ошибка чтения всех GPIO MCP: %u", static_cast<unsigned int>(_status));
			return false;
		}
		states = _states;
		return true;
	}

};


////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
#endif    // EngModelPinControl_h
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////