////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Работа с игровым полем. Должен находится в одной папке с EngModel.ino.
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#ifndef EngModelField_h
#define EngModelField_h

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// БИБЛИОТЕКИ //
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#include <stdint.h>
#include <array>
#include <bitset>
#include <Arduino.h>
#include "EngModelFieldTypes.h"
#include "EngModelSettings.h"
#include "EngModelPinControl.h"
#include "TonTimer.h"

static_assert(F_SIZE < 31, "Для игрового поля на более 30 контактов не подойдет тип uint32_t для хранения состояния пинов. Поправь все переменные в коде.");

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// ОБЪЯВЛЕНИЯ //
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

FScanResult fConfirmedScanResult = FScanResult::NOT_SCANNED;	// Подтвержденный текущий результат сканирования поля
FCombination fConfirmedCombination = {};						// Подтвержденная текущая комбинация на игровом поле
static bool fSafetyBlock = true;								// Блокировка сканирования до успешной инициализации поля чтобы не спалить пины КЗ

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// ФУНКЦИИ //
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// Вывод всех соединений комбинации в лог
/* 
Например:
[I] F01 <-> F07
[I] F04 <-> F12
[I] F15 <-> F23
*/
void fLogCombination(const FCombination& combination) {
    for (uint8_t i = 1; i <= F_SIZE; i++) {
        // Выводить каждое соединение только один раз
        if (combination[i] > i) {
            log_i("F%02u <-> F%02u",
                i,
                static_cast<unsigned int>(combination[i]));
        }
    }
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Инициализация пинов, TRUE при успехе, при FALSE нельзя выполнять сканирование поля - риск КЗ
bool fInit(PinControl& pinControl) {

	fSafetyBlock = true;

	// Все пины поля в режим входа с подтяжкой
	bool _ok = true;
	for (u8_t i = 1; i <= F_SIZE; i++) {
		if (!pinControl.pinMode(F_PINS[i], INPUT_PULLUP)) {
			log_e("Ошибка перевода в INPUT_PULLUP контакта поля F%02u", i);
			_ok = false;
		}
	}
	if (!_ok) return false;

	// Записать во все пины FALSE чтобы при переводе в OUTPUT во время сканирования на них не появлялось напряжение
	_ok = true;
	for (u8_t i = 1; i <= F_SIZE; i++) {
		if (!pinControl.digitalWrite(F_PINS[i], false)) {
			log_e("Ошибка записи LOW в контакт поля F%02u", i);
			_ok = false;
		}
	}
	if (!_ok) return false;

	fSafetyBlock = false;
	log_d("Инициализация игрового поля ОК.");
	return true;
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Читает текущее состояние всех контактов поля, TRUE при успехе, результат в states (бит states соответствует номеру пина F01-F.., бит 0 не используется, неиспользуемые всегда равны нулю)
bool fReadAll(PinControl& pinControl, uint32_t &states) {

	states = 0;

    // Считать MCP
    uint16_t _mcpStates = 0;
    if (!pinControl.readAllMcp(_mcpStates)) {
        return false;
    }

	// Считать и запаковать в uint32 состояния контактов
    uint32_t _states = 0;
    for (uint8_t i = 1; i <= F_SIZE; i++) {

        const auto& _pin = F_PINS[i];	// Текущий пин в таблице подключения
        bool _state = false;

        switch (_pin.device) {

            // ESP32
            case PinControl::Device::ESP:
                if (!pinControl.digitalRead(_pin, _state)) {
                    return false;
                }
                break;

            // MCP23017
            case PinControl::Device::MCP:
                _state = bitRead(_mcpStates, _pin.pin);
                break;

            // Неопределённое устройство
            default:
                log_e("Неизвестное устройство контакта F%02u", i);
                return false;
        }

        // Записать состояние в соответствующий бит
        bitWrite(_states, i, _state);
    }

    // Сохранить результат только при успешном чтении всех контактов
    states = _states;
    return true;
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Проверяет состояние поля не во время сканирования. На всех контактах должно быть TRUE - иначе где-то КЗ, неправильная сборка устройства, устройство залило водой и т.д.
// Возвращает TRUE если все ОК, FALSE при ошибке
bool fCheckIdleState(PinControl& pinControl) {

	// Маска всех используемых контактов игрового поля
	constexpr uint32_t MASK = (1UL << (F_SIZE + 1)) - 2;

	// Прочитать все контакты поля
	uint32_t _states = 0;
	bool _readOk = fReadAll(pinControl, _states);

	if (!_readOk) {
		// Ошибка чтения контактов
		log_e("Ошибка чтения контактов при проверке исходного состояния поля.");
		return false;
	}

	if (_states != MASK) {
		// Состояние контактов неправильное (все использующиеся должны быть TRUE если не идет сканирование)
		log_e(
			"Неправильное состояние поля когда не идет сканирование. Обнаружено состояние: %s, должно быть: %s. F01 здесь второй справа.", 
			std::bitset<F_SIZE + 1>(_states).to_string().c_str(),
			std::bitset<F_SIZE + 1>(MASK).to_string().c_str()
		);
		return false;
	}

	// Все проверки прошли успешно
	return true;

}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Выполняет сканирование игрового поля, для внутреннего использования, не вызывать извне!
// При результате OK записывает обнаруженную комбинацию в combination
FScanResult fScan(PinControl& pinControl, FCombination& combination) {

    combination.fill(FContact::NONE);

	// Маска всех используемых контактов игрового поля
    constexpr uint32_t MASK = (1UL << (F_SIZE + 1)) - 2;

    // Проверить исходное состояние всех контактов
    if (!fCheckIdleState(pinControl)) {
		// Недопустимое состояние контактов
        return FScanResult::IDLE_ERROR;
    }

    // Массив всех контактов, значение каждого элемента - состояние всех контактов когда контакт с этим индексом был активирован (значение бита = 1 - соединен с активированным)
    std::array<uint32_t, F_SIZE + 1> _groups = {};

    // Последовательно активировать каждый контакт поля (перевести в OUTPUT LOW) и считать результаты
    for (uint8_t i = 1; i <= F_SIZE; i++) {

        // Активировать контакт
        // В выходной защёлке уже записан LOW при fInit()
        if (!pinControl.pinMode(F_PINS[i], OUTPUT)) {
            log_e("Ошибка активации контакта F%02u", i);
			// Попытка немедленно освободить такой контакт в целях безопасности
			if (!pinControl.pinMode(F_PINS[i], INPUT_PULLUP)) {
				log_e("Не удалось экстренно освободить контакт F%02u", i);
			}
			else {
				log_w("Контакт F%02u экстренно освобожден.", i);
			}
			return FScanResult::IO_ERROR;
        }

        // Дождаться завершения переходных процессов
        delayMicroseconds(F_SCAN_SETTLE_US);

        // Прочитать состояние всех контактов
        uint32_t _states = 0;
        bool _readOk = fReadAll(pinControl, _states);

        // Освободить активный контакт
        if (!pinControl.pinMode(F_PINS[i], INPUT_PULLUP)) {
            log_e("Ошибка освобождения контакта F%02u", i);
            return FScanResult::IO_ERROR;
        }

        // Дождаться восстановления HIGH на освобождённых контактах
        delayMicroseconds(F_SCAN_SETTLE_US);

        // Проверить результат чтения
        if (!_readOk) {
			log_e("Ошибка чтения поля при сканировании контакта F%02u", i);
            return FScanResult::IO_ERROR;
        }

        // Проверить в прочитанном состоянии контакт который был активен - он должен быть LOW
        if (bitRead(_states, i)) {
            log_e("Активированный контакт F%02u имеет HIGH в то время как должен иметь LOW.", i);
            return FScanResult::IO_ERROR;
        }

        // Сохранить маску всех используемых контактов с уровнем LOW
        _groups[i] = (~_states) & MASK;
    }

    // Проверить согласованность считанных групп
    for (uint8_t i = 1; i <= F_SIZE; i++) {
        for (uint8_t j = 1; j <= F_SIZE; j++) {
            if (bitRead(_groups[i], j)) {
                // Соединенные друг с другом контакты должны принадлежать одной и той же группе
                if (_groups[i] != _groups[j]) {
					log_v(
						"Несогласованные группы F%02u и F%02u: %s != %s",
						i,
						j,
						std::bitset<F_SIZE + 1>(_groups[i]).to_string().c_str(),
						std::bitset<F_SIZE + 1>(_groups[j]).to_string().c_str()
					);
                    return FScanResult::UNSTABLE;
                }
            }
        }
    }

    // Сформировать комбинацию
    FCombination _combination = {};
    for (uint8_t i = 1; i <= F_SIZE; i++) {
        uint8_t _connectedCount = 0;
        for (uint8_t j = 1; j <= F_SIZE; j++) {
            // Не учитывать сам активированный контакт
            if (i == j) continue;
            if (bitRead(_groups[i], j)) {
                _connectedCount++;
                if (_connectedCount > 1) {
					// Обнаружено соединение более двух контактов
					log_v(
						"Соединение трех или более контактов: F%02u, группа %s. "
						"Не подтверждено таймером.",
						i,
						std::bitset<F_SIZE + 1>(_groups[i]).to_string().c_str()
					);
                    return FScanResult::TOO_MANY_CONTACTS;
                }
                _combination[i] = static_cast<FContact>(j);
            }
        }
    }

    // Сохранить результат только при успешном сканировании
    combination = _combination;

    return FScanResult::OK;
}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Поиск комбинаций, вызывать каждый цикл, возвращает true когда данные сканирования изменились, обновляет переменные с текущими подтвержденными данными сканирования
bool fProcessing(PinControl& pinControl) {

	if (fSafetyBlock) {
		// Активна блокировка сканирования
		log_v("Попытка продолжения сканирования при блокировке безопасности fSafetyBlock. Ошибка в программе.");
		return false;
	}

	// Данные текущего сканирования
	FCombination _combination = {};
	FScanResult _scanResult = fScan(pinControl, _combination);

	// Данные прошлого сканирования
	static FCombination prevCombination = _combination;
	static FScanResult prevScanResult = _scanResult;

	// Прошлые подтвержденные данные
	const FCombination _prevConfirmedCombination = fConfirmedCombination;
	const FScanResult _prevConfirmedScanResult = fConfirmedScanResult;
	
	// Проверить результат сканирования
	switch (_scanResult) {
		case FScanResult::IDLE_ERROR:
		case FScanResult::IO_ERROR:
			// Критические ошибки - подтверждаются сразу при появлении
			fConfirmedScanResult = _scanResult;
			fConfirmedCombination = FCombination{};
			fSafetyBlock = true;
			log_e("Критическая ошибка. Сканирование поля заблокировано до успешной переинициализации пинов.");
			break;
		case FScanResult::OK:
		case FScanResult::TOO_MANY_CONTACTS:
		case FScanResult::UNSTABLE:
			// Состояния, требующие подтверждения по таймеру
			static TonTimer resultTimer;
			resultTimer.Parameters(
				(_scanResult == prevScanResult && _combination == prevCombination),
				static_cast<float>(		// Для UNSTABLE увеличенное время
					_scanResult == FScanResult::UNSTABLE
					? F_SCAN_CONFIRM_UNSTABLE_MS
					: F_SCAN_CONFIRM_MS
				),
				TimeFormat::Miliseconds
			);
			if (resultTimer.Q()) {
				// Результаты сканирования подтверждены таймером
				fConfirmedScanResult = _scanResult;
				fConfirmedCombination = _combination;
			}
			break;
		default:
			log_e("Недопустимый FScanResult: %u", static_cast<uint8_t>(_scanResult));
			fSafetyBlock = true;
			log_e("Критическая ошибка. Сканирование поля заблокировано до успешной переинициализации пинов.");
			fConfirmedScanResult = FScanResult::IO_ERROR;
			fConfirmedCombination = FCombination{};
			break;
	}

	// Обнаружение изменения подтвержденных данных сканирования
	bool _newFlag = false;
	if (fConfirmedScanResult != _prevConfirmedScanResult || fConfirmedCombination != _prevConfirmedCombination) {
		_newFlag = true;
	}

	// Обновление прошлых данных сканирования для следующего вызова
	prevCombination = _combination;
	prevScanResult = _scanResult;

	return _newFlag;

}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
#endif    // EngModelField_h
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////