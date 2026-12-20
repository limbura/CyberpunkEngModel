////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// МОДЕЛЬ ИНЖЕНЕРИИ //
// Плата ESP32C3 Dev Module, режим памяти DIO, CDC on boot enabled
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// Библиотеки ------------------------------------------------------------------------------------------------------------------------------------------------------
#include <SimpleSerialPrint.h>							// Вывод в serial от Ереси
#include "TonTimer.h"									// TON timer
#include "EngModelSettings.h"							// Конфигурируемые настройки
#include "EngModelField.h"								// Работа с игровым полем
#include "EngModelRecipes.h"							// Рецепты для сборки инженером
#include "EngModelTFT.h"								// TFT дисплей
#include <buildTime.h>									// Дата время компиляции
//#include <Preferences.h>								// Энергонезависимая память EEPROM Preferences (NVS)
#include <esp_task_wdt.h>								// Вотчдог
#include "EngModelPinControl.h"							// Работа с пинами ESP и MCP

// Глобальные переменные -------------------------------------------------------------------------------------------------------------------------------------------

//Preferences 		preferences;						// Объект для работы с энергонезависимой памятью
PinControl pinControl(PinControl::Config{				// Работа с пинами ввода-вывода
	MCP_ADDR,
	MCP_PIN_I2C_SDA,
	MCP_PIN_I2C_SCL,
	MCP_I2C_FREQ
});

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// ФУНКЦИИ //
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
void setup() {
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

	// Serial -------------------------------------------------------------------------------------------------------------------------------------------------------
	Serial.begin(115200);
	Serial.setDebugOutput(true);	// Установить Serial как выход для встроенного логгирования

	// Вотчдог -----------------------------------------------------------------------------------------------------------------------------------------------------
	// Инициализация по умолчанию выполняется автоматически ESP-IDF, время по умолчанию CONFIG_ESP_TASK_WDT_TIMEOUT_S = 5 секунд
	// Также контроллируется IDLE0, IDLE1 нет
	esp_task_wdt_config_t wdtConfig = {
		.timeout_ms = WATCHDOG_TIME,		// Время в мс (по умолчанию 5 сек)
		.idle_core_mask = 1 << 0,			// Перезагрузка если ядро 0 долго не было в IDLE (так сделано по умолчанию)
		.trigger_panic = true				// При срабатывании выполнить panic handle
	};
	esp_err_t _wdtStatus = esp_task_wdt_reconfigure(&wdtConfig);	// Переконфигурировать wdt
	if (_wdtStatus != ESP_OK) {
    	log_e("Ошибка настройки WDT: %s", esp_err_to_name(_wdtStatus));
	}
	enableLoopWDT();	// Добавить к контролю setup и loop (в задаче taskLoop), также включает автоматический сброс вотчдог каждый цикл
	_wdtStatus = esp_task_wdt_status(nullptr);
	if (_wdtStatus != ESP_OK) {
		log_e("Задача loop не контролируется WDT: %s", esp_err_to_name(_wdtStatus));
	}

	// Приветствие пользователю в Serial
	#pragma region Hello
	ENTER;
	PRINTL("//////////////////////////////////////////////////////////////////////////////");
	PRINTL("Модель инженерии на ПРИ Cyberpunk.");
	PRINTL("(с) МГ НОЧНАЯ СТРАЖА и ДМИТРИЙ *ЕРЕСЬ* ЕРИСОВ, 2026-2027гг.");
	PRINTL2("\nЗапуск устройства на плате: ", ARDUINO_BOARD);
	PRINT("Дата компиляции: ");
	PRINT(BUILD_YEAR);
	PRINT(".");
	PRINT(BUILD_MONTH);
	PRINT(".");
	PRINT(BUILD_DAY);
	PRINT(" ");
	PRINT(BUILD_HOUR);
	PRINT(":");
	PRINT(BUILD_MIN);
	PRINT(":");
	PRINTL(BUILD_SEC);
	ENTER;
	#pragma endregion

	// MCP расширитель пинов ----------------------------------------------------------------------------------------------------------------------------------------
	pinControl.mcpInit();

	// TFT дисплей --------------------------------------------------------------------------------------------------------------------------------------------------
	tftInit(pinControl);

	// Игровое поле -------------------------------------------------------------------------------------------------------------------------------------------------
	if (!fInit(pinControl)) {
		// Ошибка инициализации пинов игрового поля - нельзя продолжать работу т.к. это может привести к КЗ при сканировании игрового поля с установленными перемычками
		log_e("Ошибка инициализации контактов игрового поля.");
		tftSetScreen(TftScreen::ErrIOError{});
		while (true) delay(1000);
	};

	tftSetScreen(TftScreen::StartupOk{});
	PRINTL("======= Запуск завершен =======");
	log_i("======= Запуск завершен =======");

}

////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
void loop() {
////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

	// Сканирование игрового поля ===================================================================================================================================

	static bool mismatchDelayTimerOn = false;		// Идет задержка до открытия экрана "комбинация не обнаружена"
	static TonTimer mismatchDelayTimer;				// Таймер задержки
	bool _scanChanged = fProcessing(pinControl);	// Состояние поля изменилось

	if (_scanChanged) {
		// Обнаружено изменение данных сканирования
		mismatchDelayTimerOn = false;				// Сброс открытия с задержкой экрана "комбинация не обнаружена"
		switch (fConfirmedScanResult) {
		case FScanResult::IDLE_ERROR:
			tftSetScreen(TftScreen::ErrIdleError{});
			log_e("FScanResult IDLE_ERROR");
			while (true) delay(1000);
			break;
		case FScanResult::IO_ERROR:
			tftSetScreen(TftScreen::ErrIOError{});
			log_e("FScanResult IO_ERROR");
			while (true) delay(1000);
			break;
		case FScanResult::TOO_MANY_CONTACTS:
			tftSetScreen(TftScreen::ErrTooManyContacts{});
			log_e("FScanResult TOO_MANY_CONTACTS (подтвержден таймером)");
			while (true) delay(1000);
			break;
		case FScanResult::UNSTABLE:
			tftSetScreen(TftScreen::ErrUnstable{});
			log_e("FScanResult UNSTABLE (подтвержден таймером)");
			while (true) delay(1000);
			break;
		case FScanResult::OK:
			// Сканирование успешно
			if (fConfirmedCombination == FCombination{}) {
				// Ничего не соединено
				tftSetScreen(TftScreen::CombEmpty{});
				log_i("Успешно обнаружено отсутствие соединений.");
			}
			else {
				// Есть соединения
				log_i("Успешно обнаружена новая комбинация:");
				fLogCombination(fConfirmedCombination);
				// Поиск совпадений собранного рецепта по базе
				bool _notFound = true;
				for (const FRecipe& recipe : F_RECIPES) {
					if (recipe.combination == fConfirmedCombination) {
						// Рецепт совпал
						tftSetScreen(TftScreen::CombMatch{
							recipe.nameLine1,
							recipe.nameLine2,
							recipe.nameLine3
						});
						_notFound = false;
						log_i("Собран рецепт: %s %s %s",
							recipe.nameLine1,
							recipe.nameLine2,
							recipe.nameLine3);
						break;
					}
				}
				if (_notFound) {
					// Рецепт отсутствует в базе
					if (tftActualScreen != TftActualScreen::COMB_MISMATCH) {
						// Экран "комбинация не найдена" пока не открыт
						if (tftActualScreen != TftActualScreen::COMB_EMPTY) {
							// Немедленно перейти на экран ожидания (если он итак не открыт)
							tftSetScreen(TftScreen::CombEmpty{});
						}
						mismatchDelayTimerOn = true; 	// Запустить переход c задержкой на экран "комбинация не найдена"
					}
					log_i("Собранная комбинация не найдена.");
				}
			}
			break;
		default:
			tftSetScreen(TftScreen::ErrIOError{});
			log_e("Неизвестный FScanResult: %u", static_cast<unsigned int>(fConfirmedScanResult));
			while (true) delay(1000);
			break;
		}
	}

	// Переход на экран "комбинация не найдена" с задержкой, сброс таймера если комбинация поменялась
	mismatchDelayTimer.Parameters(mismatchDelayTimerOn && !_scanChanged, MISMATCH_DELAY, TimeFormat::Seconds);
	if (mismatchDelayTimer.Q()) {
		mismatchDelayTimerOn = false;
		tftSetScreen(TftScreen::CombMismatch{});
	}

}