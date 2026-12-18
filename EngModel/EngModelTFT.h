//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// Методы методы инженерии для работы с TFT дисплеем //
//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#ifndef EngModelTFT_h
#define EngModelTFT_h

//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// БИБЛИОТЕКИ //
//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#include <Adafruit_ST7735.h>							// TFT Дисплей
#include <Display_Fonts/Marske20RusEdit22.h>			// Шрифт для TFT дисплея с кириллицей (заранее подготовленный скриптом) - также подправлены ручками символы и их позиции, а $ и & заменены на другие особые
#include <Display_Fonts/Marske50RusEdit3.h>				// Шрифт для TFT дисплея с кириллицей (заранее подготовленный скриптом) - большой для времени
#include "EngModelSettings.h"                           // Настройки дисплея терминала
#include "EngModelPinControl.h"							// Для работы с RST пином который подключен к расширителю пинов MCP

//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// ОБЪЯВЛЕНИЯ //
//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#pragma region vars

Adafruit_ST7735 	tft(&SPI, -1, TFT_PIN_DC, -1);										// TFT дисплей, пин CS подключен к GND, RST подключен к MCP и управляется вручную
uint16_t 			tftFontHeight 						= 0;							// Типографская высота текущего шрифта
int16_t 			tftFontBase 						= 0;							// Смещение по вертикали верхней точки текста относительно baseline у текущего шрифта (base)

// Параметры используемых шрифтов
namespace TftFontsParameters {
	const uint16_t 	MARSKE_20_HEIGHT 					= 20;							// Высота текста
	const int16_t 	MARSKE_20_BASE 						= -16;							// Смещение верхней точки относительно baseline (в норме отрицательное число)
	const uint16_t 	MARSKE_50_HEIGHT 					= 50;							// Высота текста
	const int16_t 	MARSKE_50_BASE 						= -40;							// Смещение верхней точки относительно baseline (в норме отрицательное число)
}

// Экраны меню и требуемые им данные
namespace TftScreen {
	struct CombEmpty {};								// Пустая комбинация
	struct CombMismatch {};								// Комбинация отсутствует в базе рецептов
	struct CombMatch {									// Комбинация совпала с одним из рецептов
		String nameLine1 = "";							// Выводимое имя рецепта, первая (или единственная) строка. Строки всегда должны заполняться в порядке необходимости от 1 до 3
		String nameLine2 = "";							// Выводимое имя рецепта, вторая строка (если не используется оставить пустой)
		String nameLine3 = "";							// Выводимое имя рецепта, третья строка (если не используется оставить пустой), если 2я строка пустая - будет проигнорировано
	};
	struct StartupOk {};								// Запуск устройства успешен
	struct Test {};										// Для тестирования
	struct ErrUnstable {};								// Несогласованное состояние поля сохраняется слишком долго - неисправность устройства, попадание воды, ошибка монтажа
	struct ErrTooManyContacts {};						// Обнаружено соединение трех или более контактов вместе - КЗ, попадание воды, ошибка монтажа
	struct ErrIdleError {};								// Неправильное состояние пинов поля не во время сканирования - неисправность устройства, ошибка монтажа
	struct ErrIOError {};								// Ошибка работы с пинами GPIO
	struct FieldTest {									// Экран тестирования правильности сборки устройства
		uint8_t testNumber = 0;							// Номер теста
	};
}

// Экраны меню для переменной tftActualScreen
enum class TftActualScreen: uint8_t {
    COMB_EMPTY,	
	COMB_MISMATCH,
	COMB_MATCH,										
    STARTUP_OK,											
    TEST,										
    ERR_UNSTABLE,									
    ERR_TOO_MANY_CONTACTS,											
    ERR_IDLE_ERROR,										
    ERR_IO_ERROR,
	FIELD_TEST
};

TftActualScreen tftActualScreen 
	= TftActualScreen::COMB_EMPTY;						// Открытый сейчас экран

// Параметры вызова функции tftPrintLines
struct TftPrintLinesOptions {
	int16_t 	top			= 0;						// Верхняя граница области, по которой центрируется группа строк (0 если надо на весь экран)
    int16_t 	bottom		= 0;						// Нижняя граница области, по которой центрируется группа строк (если 0 то будет tft.height т.е. весь экран)
    uint16_t 	interval	= 10;						// Расстояние между строчками
};

#pragma endregion

//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// ТЕХНИЧЕСКИЕ ФУНКЦИИ //
//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#pragma region techFoo

// Очищает экран и заливает его выбранным цветом (по умолчанию цвет стороны восток/запад)
void tftClearScreen(uint16_t colorBack, uint16_t colorText) {
	tft.setTextColor(colorText);
	tft.fillScreen(colorBack);
}

//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// Меняет шрифт и заново вычисляет типографскую высоту нового (в том числе по символам кирилицы!)
void tftSetFont(const GFXfont *font) {
	tft.setFont(font);
	// Настроить высоту шрифта и смещение baseline
    if (font == &Marske20) {
		// Marske 20
		tftFontHeight = TftFontsParameters::MARSKE_20_HEIGHT;
		tftFontBase = TftFontsParameters::MARSKE_20_BASE;
	}
	else if (font == &Marske50) {
		// Marske 50
		tftFontHeight = TftFontsParameters::MARSKE_50_HEIGHT;
		tftFontBase = TftFontsParameters::MARSKE_50_BASE;
	}
	else {
		// Другой шрифт TODO
		log_e("Задан неподдерживаемый шрифт.");
	}
}

//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// Обрезает выводимый текст если он шире maxWidth (в пикселях) и добавляет в конце "..." в случае обрезки
// Если maxWidth не задан, считает максимальной шириной ширину дисплея
template <typename AnyType>
String tftTrimLine(const AnyType& value, uint16_t maxWidth = tft.width()) {

	String _text = String(value);									// Преобразовать переменную в строку

    // Проверить, помещается ли строка
    int16_t _x1, _y1;
    uint16_t _w, _h;
    tft.getTextBounds(_text, 0, 0, &_x1, &_y1, &_w, &_h);

    if (_w <= maxWidth) {
		// Строка помещается - вернуть как есть
        return _text;
    }

	// Многоточие и его ширина
    const String _ellipsis = "...";
    tft.getTextBounds(_ellipsis, 0, 0, &_x1, &_y1, &_w, &_h);	    // Определить ширину многоточия
    if (_w > maxWidth) {
		// Задана такая максимальная ширина что даже многоточие не поместится
        return "";
    }

    String _result;
    // Определить момент до какого символа текст помещается
    for (size_t _i = 0; _i < _text.length();) {
		// Вычислить длину текущего символа в байтах т.к. length возвращает число байт, а кирилица занимает по 2 байта на символ
        uint8_t _c = _text[_i];
        size_t _charLength;
        if ((_c & 0x80) == 0) {
            _charLength = 1;				// ASCII 1 байт на символ
        }
        else if ((_c & 0xE0) == 0xC0) {
            _charLength = 2;				// UTF-8 2 байта на символ
        }
        else if ((_c & 0xF0) == 0xE0) {
            _charLength = 3;				// UTF-8 3 байта на символ
        }
        else if ((_c & 0xF8) == 0xF0) {
            _charLength = 4;				// UTF-8 4 байта на символ
        }
        else {
            break;
        }

        String _nextChar = _text.substring(_i, _i + _charLength);	// Извлечь текущий символ с учетом его длины
        String _test = _result + _nextChar + _ellipsis;				// Добавить очередной символ и многоточие к формируемой строке
        tft.getTextBounds(_test, 0, 0,&_x1, &_y1,&_w, &_h);			// Вычислить длину строки после добавления к ней очередного символа
        if (_w > maxWidth) {
            break;													// Следующий символ вместе с ... уже не помещается
        }

        _result += _nextChar;										// С очередным символом все еще помещается, добавить его к строке
        _i += _charLength;
    }

    return _result + _ellipsis;										// Вернуть обрезанную строку с многоточием
}

//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// Выводит указанный текст/переменную по координатам (y это координата СРЕДНЕЙ ЛИНИИ строки текста)
template <typename AnyType>
void tftPrint(const AnyType& value, uint16_t x, uint16_t y) {
    tft.setCursor(x, y);
    tft.print(tftTrimLine(value));							// Вывести текст проверив влезает ли он в экран, если нет обрезать
}

// Выводит указанный текст/переменную в центре по оси X, на высоте y (y это координата СРЕДНЕЙ ЛИНИИ строки текста)
template <typename AnyType>
void tftPrint(const AnyType& value, int16_t y) {
	String _text = String(value);
	_text = tftTrimLine(_text);								// Проверить влезает ли текст в экран если нет обрезать
    int16_t _x1, _y1;
    uint16_t _w, _h;
    tft.getTextBounds(_text, 0, y, &_x1, &_y1, &_w, &_h);
    int16_t _x = (tft.width() - _w) / 2 - _x1;
    tft.setCursor(_x, y);
    tft.print(_text);
}

// Выводит указанный текст/переменную в центре по осям X и Y
template <typename AnyType>
void tftPrint(const AnyType& value) {
	String _text = String(value);
	_text = tftTrimLine(_text);								// Проверить влезает ли текст в экран если нет обрезать
    int16_t _x1, _y1;
    uint16_t _w, _h;
    tft.getTextBounds(_text, 0, 0, &_x1, &_y1, &_w, &_h);
    int16_t _x = (tft.width() - _w) / 2 - _x1;
    int16_t _y = (tft.height() - _h) / 2 - _y1;
    tft.setCursor(_x, _y);
    tft.print(_text);
}

//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// Выводит несколько строк текста, каждая строка по центру по X, весь блок в середине области между options.top и options.botton (по умолчанию весь экран), с интервалом между строками options.interval
// Примеры вызовов: 
// tftPrintLines(TftPrintLinesOptions{}, "В лесу", "родилась", "елочка"); 			- во весь экран, интервал между строк стандартный
// tftPrintLines(TftPrintLinesOptions{0,20}, "В лесу", "родилась"); 				- в середине области от 0 до 20, интервал между строк стандартный
// tftPrintLines(TftPrintLinesOptions{10,0,5}, "В лесу");							- в середине области от 10 до конца экрана, интервал между строк 5 пикселей
template <typename... Args>
void tftPrintLines(const TftPrintLinesOptions& options, const Args&... lines) {
	static_assert(sizeof...(lines) > 0, 
		"tftPrintLines требует минимум одну строку");								// Защита от вызова без единой строки аргументов: компилятор выдаст ошибку при попытке так вызвать
    String _lines[] = {String(lines)...};											// Переместить массив аргументов в массив строк
    constexpr size_t N = sizeof...(lines);											// N = количество переданных строк для вывода
	int16_t _bottom = (options.bottom == 0) ? tft.height() : options.bottom;		// Нижняя граница блока: tft.height если задан 0, иначе заданный параметр
    uint16_t _lineStep = tftFontHeight + options.interval;							// Шаг между base line соседних строк
    uint16_t _totalHeight = tftFontHeight * N + options.interval * (N - 1);			// Общая высота блока
    int16_t _blockTop = options.top + ((_bottom - options.top) - _totalHeight) / 2;	// Верх блока
    for (size_t _i = 0; _i < N; _i++) {
		_lines[_i] = tftTrimLine(_lines[_i]);										// Проверить влезает ли текст в экран если нет обрезать
		int16_t _x1, _y1;
    	uint16_t _w, _h;
        tft.getTextBounds(_lines[_i], 0, 0, &_x1, &_y1, &_w, &_h);					// Определить ширину текущей строки
        int16_t _x = (tft.width() - _w) / 2 - _x1;									// Центрировать строку по X
        int16_t _lineTop = _blockTop + _i * _lineStep;								// Положение верхней границы строки
        int16_t _y = _lineTop - tftFontBase;										// Координата base по верхней границе
        tft.setCursor(_x, _y);
        tft.print(_lines[_i]);
    }
}

//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// Форматирует число добавляя пробелы каждые три знака для удобного восприятия
// Если указаны единицы измерения unit, добавляет в конце пробел и единицы измерения, иначе ничего не добавляет
String tftFormatNumber(int32_t balance, const String& unit = "") {
    String _result = String(balance);
    // Если в начале знак минус, добавить пробел после него и пропустить при подсчете символов
	uint8_t _start = 0;							// Позиция первой цифры
	if (_result[0] == '-') {
		// Баланс отрицательный
		_result = "- " + _result.substring(1);	// Добавить пробел после знака минуса
		_start = 2;								// Цифры начинаются с позиции 2
	}
    // Добавить пробелы справа налево каждые 3 цифры
    for (int _i = _result.length() - 3; _i > _start; _i -= 3) {
        _result = _result.substring(0, _i) + " " + _result.substring(_i);
    }
    // Добавить единицу измерения, если она указана
    if (unit != "") {
        _result += " ";
        _result += unit;
    }
    return _result;
}

//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// Инициализация дисплея, ссылка на объект PinControl для управления ногой Reset дисплея в ручном режиме т.к. она подключена к MCP
// При ошибках зависает в цикле, требует внешней перезагрузки или watchdog
void tftInit(PinControl &pinControl) {

	// Инициализация SPI - MISO не используется т.к. дисплей ничего не отправляет, CS (SS) всегда подключен к GND т.к. одно устройство на шине
	if (!SPI.begin(TFT_PIN_SPI_SCK, -1, TFT_PIN_SPI_MOSI, -1)) {
		log_e("Ошибка инициализации SPI.");
		while (true) delay(1000);
	}
	log_d("Инициализация SPI OK.");

	// Аппаратный сброс дисплея
	if (!pinControl.digitalWrite(TFT_PIN_RST, false)) {
		// Ошибка установки сброса в 0
		log_e("Ошибка выключения пина RST дисплея.");
		while (true) delay(1000);
	}
	if (!pinControl.pinMode(TFT_PIN_RST, OUTPUT)) {
		// Ошибка переключения сброса в Output
		log_e("Ошибка переключение пина RST дисплея на Output.");
		while (true) delay(1000);
	}
	delay(100);
	if (!pinControl.digitalWrite(TFT_PIN_RST, true)) {
		// Ошибка установки сброса в 1
		log_e("Ошибка включения пина RST дисплея.");
		while (true) delay(1000);
	}
	delay(200);
	log_d("Сброс TFT выполнен.");

	tft.initR(INITR_BLACKTAB);							// Инициализация
	tft.setRotation(TFT_ROTATION);						// Положение дисплея
	tftSetFont(&Marske20);								// Установка шрифта
	//tft.setTextSize(1);								// Масштаб шрифта (допустимые значения 1, 2, 3)
	// tft.setTextColor(ST77XX_WHITE, ST77XX_BLUE); 	// Второй аргумент красит фон непосредственно в районе самого текста
	tft.setTextWrap(false);								// Отключить перенос не влезающего текста на новую строку. Важно: если true getTextBounds будет тоже выдавать ширину с учетом переноса! 
	tftClearScreen(TFT_COLOR_BACK_EMPTY, TFT_COLOR_TEXT_EMPTY);
	tftPrint("TFT INIT OK");
	log_d("Инициализация TFT завершена.");
}

#pragma endregion

//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
// ФУКЦИИ ЭКРАНОВ МЕНЮ //
//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

#pragma region screenFoo

// Изменение динамических параметров экранов, вызывать каждый цикл
void tftProcessing() {

}

//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

// Переход на экран, принимает тип экрана и необходимые аргументы для наличии
// Пример вызова: tftSetScreen(TftScreen::Balance{name,balance}); или tftSetScreen(TftScreen::Connecting{});
void tftSetScreen(const TftScreen::CombEmpty& screen) {
	tftActualScreen = TftActualScreen::COMB_EMPTY;
	tftClearScreen(TFT_COLOR_BACK_EMPTY, TFT_COLOR_TEXT_EMPTY);
	log_i("Открыт экран CombEmpty");
	tftPrintLines(TftPrintLinesOptions{},
		"МОДУЛЬ",
		"СБОРКИ:",
		"АНАЛИЗ",
		"СХЕМЫ..."
	);
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// Переход на экран, принимает тип экрана и необходимые аргументы для наличии
// Пример вызова: tftSetScreen(TftScreen::Balance{name,balance}); или tftSetScreen(TftScreen::Connecting{});
void tftSetScreen(const TftScreen::CombMismatch& screen) {
	tftActualScreen = TftActualScreen::COMB_MISMATCH;
	tftClearScreen(TFT_COLOR_BACK_MISMATCH, TFT_COLOR_TEXT_MISMATCH);
	log_i("Открыт экран CombMismatch");
	tftPrintLines(TftPrintLinesOptions{},
		"АНАЛИЗ",
		"СХЕМЫ:",
		"СИНТЕЗ",
		"НЕВОЗМОЖЕН"
	);
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// Переход на экран, принимает тип экрана и необходимые аргументы для наличии
// Пример вызова: tftSetScreen(TftScreen::Balance{name,balance}); или tftSetScreen(TftScreen::Connecting{});
void tftSetScreen(const TftScreen::CombMatch& screen) {

	tftActualScreen = TftActualScreen::COMB_MATCH;
	tftClearScreen(TFT_COLOR_BACK_MATCH, TFT_COLOR_TEXT_MATCH);

	const String _MESSAGE_LINE_1 = "СИНТЕЗ";
	const String _MESSAGE_LINE_2 = "ЗАВЕРШЕН:";
	String _nameLine1 = screen.nameLine1;
	String _nameLine2 = screen.nameLine2;
	String _nameLine3 = screen.nameLine3;

	// Удаление лишних пробелов / табуляций / переноса строк
	_nameLine1.trim();
	_nameLine2.trim();
	_nameLine3.trim();

	// Если вторая строка пустая, а третья нет - переместить третью на вторую
	if (_nameLine2.isEmpty() && !_nameLine3.isEmpty()) {
		_nameLine2 = _nameLine3;
		_nameLine3 = "";
	}

	// Форматирование вывода в зависимости от количества строк имени
	if (_nameLine1.isEmpty()) {
		// Первая строка пустая
		log_e("Открыт экран CombMatch. Первая строка имени рецепта пуста, на экран выведена ошибка.");
		tftPrintLines(TftPrintLinesOptions{},
			"СИНТЕЗ ОК",
			"СБОЙ ОТЧЕТА",
			"СООБЩИ",
			"МАСТЕРУ"
		);
	}
	else if (_nameLine2.isEmpty() && _nameLine3.isEmpty()) {
		// Название из одной строки
		log_i("Открыт экран CombMatch, название из одной строки.");
		tftPrintLines(TftPrintLinesOptions{},
			_MESSAGE_LINE_1,
			_MESSAGE_LINE_2,
			" ",
			_nameLine1
		);
	}
	else if (_nameLine3.isEmpty()) {
		// Название из двух строк
		log_i("Открыт экран CombMatch, название из двух строк.");
		tftPrintLines(TftPrintLinesOptions{},
			_MESSAGE_LINE_1,
			_MESSAGE_LINE_2,
			_nameLine1,
			_nameLine2
		);
	}
	else {
		// Название из трех строк
		log_i("Открыт экран CombMatch, название из трех строк.");
		tftPrintLines(TftPrintLinesOptions{},
			"СИНТЕЗ ОК:",
			_nameLine1,
			_nameLine2,
			_nameLine3
		);
	}
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// Переход на экран, принимает тип экрана и необходимые аргументы для наличии
// Пример вызова: tftSetScreen(TftScreen::Balance{name,balance}); или tftSetScreen(TftScreen::Connecting{});
void tftSetScreen(const TftScreen::StartupOk& screen) {
	tftActualScreen = TftActualScreen::STARTUP_OK;
	tftClearScreen(TFT_COLOR_BACK_EMPTY, TFT_COLOR_TEXT_EMPTY);
	log_i("Открыт экран StartupOk.");
	tftPrintLines(TftPrintLinesOptions{},
		"СИСТЕМЫ",
		"АКТИВНЫ.",
		"АНАЛИЗ",
		"КОНТУРОВ..."
	);
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// Переход на экран, принимает тип экрана и необходимые аргументы для наличии
// Пример вызова: tftSetScreen(TftScreen::Balance{name,balance}); или tftSetScreen(TftScreen::Connecting{});
void tftSetScreen(const TftScreen::Test& screen) {
	tftActualScreen = TftActualScreen::TEST;
	tftClearScreen(TFT_COLOR_BACK_EMPTY, TFT_COLOR_TEXT_EMPTY);
	log_w("Открыт экран Test.");
	// tftPrint("АБВГДЕЖЗ",23);
	// tftPrint("ИЙКЛМНОП",46);
	// tftPrint("РСТУФХЦЧ",69);
	// tftPrint("ШЩЬЫЪЭЮЯ",92);
	// tftPrint("абвгдежз",23);
	// tftPrint("ийклмноп",46);
	// tftPrint("рстуфхцч",69);
	// tftPrint("шщъыьэюя",92);
	// tftPrint("12345678",23);
	// tftPrint("90ABCDEF",46);
	// tftPrint("GHIJKLMN",69);
	// tftPrint("OPQRSTUV",92);
	// tftPrint("WXYZ#!()",115);
	tftPrintLines(TftPrintLinesOptions{0,tft.height(),1},
		"АБВГДЕЖЗ",
		"ИЙКЛМНОП",
		"РСТУФХЦЧ",
		"ШЩЬЫЪЭЮЯ",
		"1234567890",
		"!@#$%^&*()_"
	);
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// Переход на экран, принимает тип экрана и необходимые аргументы для наличии
// Пример вызова: tftSetScreen(TftScreen::Balance{name,balance}); или tftSetScreen(TftScreen::Connecting{});
void tftSetScreen(const TftScreen::ErrUnstable& screen) {
	tftActualScreen = TftActualScreen::ERR_UNSTABLE;
	tftClearScreen(TFT_COLOR_BACK_ERROR,TFT_COLOR_TEXT_ERROR);
	log_e("Открыт экран ErrUnstable.");
	tftPrintLines(TftPrintLinesOptions{},
		"КОНТУРЫ",
		"НЕСТАБИЛЬНЫ",
		"СООБЩИ",
		"МАСТЕРУ"
	);
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// Переход на экран, принимает тип экрана и необходимые аргументы для наличии
// Пример вызова: tftSetScreen(TftScreen::Balance{name,balance}); или tftSetScreen(TftScreen::Connecting{});
void tftSetScreen(const TftScreen::ErrTooManyContacts& screen) {
	tftActualScreen = TftActualScreen::ERR_TOO_MANY_CONTACTS;
	tftClearScreen(TFT_COLOR_BACK_ERROR,TFT_COLOR_TEXT_ERROR);
	log_e("Открыт экран ErrTooManyContacts.");
	tftPrintLines(TftPrintLinesOptions{},
		"СЛИЯНИЕ",
		"КОНТУРОВ",
		"СООБЩИ",
		"МАСТЕРУ"
	);
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// Переход на экран, принимает тип экрана и необходимые аргументы для наличии
// Пример вызова: tftSetScreen(TftScreen::Balance{name,balance}); или tftSetScreen(TftScreen::Connecting{});
void tftSetScreen(const TftScreen::ErrIdleError& screen) {
	tftActualScreen = TftActualScreen::ERR_IDLE_ERROR;
	tftClearScreen(TFT_COLOR_BACK_ERROR,TFT_COLOR_TEXT_ERROR);
	log_e("Открыт экран ErrIdleError.");
	tftPrintLines(TftPrintLinesOptions{},
		"АНОМАЛИЯ",
		"НАПРЯЖЕНИЯ",
		"СООБЩИ",
		"МАСТЕРУ"
	);

}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// Переход на экран, принимает тип экрана и необходимые аргументы для наличии
// Пример вызова: tftSetScreen(TftScreen::Balance{name,balance}); или tftSetScreen(TftScreen::Connecting{});
void tftSetScreen(const TftScreen::ErrIOError& screen) {
	tftActualScreen = TftActualScreen::ERR_IO_ERROR;
	tftClearScreen(TFT_COLOR_BACK_ERROR, TFT_COLOR_TEXT_ERROR);
	log_e("Открыт экран ErrIOError.");
	tftPrintLines(TftPrintLinesOptions{},
		"ОТКАЗ",
		"ПЕРИФЕРИИ",
		"СООБЩИ",
		"МАСТЕРУ"
	);
}

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// Переход на экран, принимает тип экрана и необходимые аргументы для наличии
// Пример вызова: tftSetScreen(TftScreen::Balance{name,balance}); или tftSetScreen(TftScreen::Connecting{});
void tftSetScreen(const TftScreen::FieldTest& screen) {
	tftActualScreen = TftActualScreen::ERR_IO_ERROR;
	tftClearScreen(TFT_COLOR_BACK_MATCH, TFT_COLOR_TEXT_MATCH);
	log_w("Открыт экран FieldTest - успешно пройден тест: %u.", screen.testNumber);
	tftPrintLines(TftPrintLinesOptions{},
		"ТЕСТ:",
		screen.testNumber,
		" ",
		"УСПЕШНО"
	);
}

#pragma endregion

//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
#endif // EngModelTFT_h
//////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////