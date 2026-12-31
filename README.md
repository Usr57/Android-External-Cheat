<img src="screenshot.png" width="750" alt="Скриншот">

## Описание
Чит на мобильные игры.

## Окружение и сборка

Проект поддерживает сборку в AIDE CMODs и в Android Studio.


### Проверенная конфигурация для Android Studio:
* **Target SDK:** 34
* **NDK Version:** 26.1.10909125
* **Android Gradle Plugin (AGP):** 8.4.1
* **Gradle:** 8.6
* **JDK:** JetBrains Runtime / OpenJDK 17.0.14

---


## Краткий гайд по использованию

Для начала работы откройте директорию `app/src/main/jni/` и отредактируйте следующие файлы:

1. **`Main.cpp`** — Укажите имя пакета целевой игры (`packageName`) и настройте основные элементы меню/модификаций.
2. **`Memory.cpp`** — Реализуйте внутренний функционал для работы с памятью (внутри файла уже присутствует множество готовых примеров).
3. **`Chams.cpp`** — Если вам нужны internal чамсы через инжект, найдите нужный шейдер и points (точки) на игрока, используя чит, после чего явно пропишите их конфигурацию в этом файле.

---


## Функционал и примеры кода


### 1. Патчинг памяти (.so) через HEX или ASM
Вы можете перейти по оффсету или хексу и записать hex или ASM инструкцию в памяти .so:
```cpp
hexPatch(pkg, "0x2f696dc", "RET", "0", "libil2cpp.so");

hexPatch(pkg, "h 97 08 00 ?? ?? 00 00 00 EB 07 00 00 ?? ?? ?? 00 98", "h C0 03 5F D6", "0", "libil2cpp.so");
```

### 2. Откат патча
Если необходимо вернуть оригинальные байты на место (только по оффсету):
```cpp
resPatch(pkg, "0x2f696dc", "0", "libil2cpp.so");
```
### 3. Перенаправление вызова метода
Перенаправление вызова инструкции B (Branch) — например, для перехвата оригинального Update() и его перенаправления на ваш собственный метод:

```cpp
hookMethod(pkg, "0x8b38b8", "0x1043040", "libil2cpp.so");
```
### 4. Перезапись полей
Позволяет изменять значения конкретных полей объектов:

```cpp
hookField(pkg, "0xC4D4B0", "10.5", "0x88", "libil2cpp.so");
```
### 5. Поиск и запись значений (например, найденные в GameGuardian):

```cpp
int ExampleOn() {
    char* pkg = const_cast<char*>(processGame.c_str());
    initXMemoryTools(pkg, MODE_ROOT);
    SetSearchRange(A_ANONYMOUS);
    
    MemorySearch(OBF("1000"), TYPE_DWORD);
    MemoryWrite("2000", 0, TYPE_DWORD);
    ClearResults();
    
    return 0;
}
```
### 6. Инжект сторонних библиотек
Вы можете заинжектить libmain.so (сгенерированную из Chams.cpp) или любую другую кастомную .so библиотеку непосредственно в процесс игры:

```cpp
injectSO(packageName, "libmain.so"); 
```

### 7. ASM чамсы
Генерация и запись ASM кода в libGLESv2.so который даёт VISIBILITY_CHECK_SHADING. Тестировалось мало. Как и Chams.cpp, это только на OpenGL игры:

```cpp
if (GenerateChams(pkg, {444, 36, 348}, "_LightColor0", patch)) {
        uint64_t cave = findCave(getPID(pkg), patch.pmtHex.size() / 2);
        if (cave) {
            snprintf(chamsFrom, sizeof(chamsFrom), "0x%llX", (unsigned long long) patch.drawRva);
            snprintf(chamsTo, sizeof(chamsTo), "0x%llX", (unsigned long long) cave);
            if (hexPatch(pkg, chamsTo, ("h " + patch.pmtHex).c_str(), "0", "libGLESv2.so") == 0)
                hookMethod(pkg, chamsFrom, chamsTo, "libGLESv2.so");
        }
    }
```



---

## Требования
- **Наличие Root-прав:** (подойдет любой root, но не клонеры).

- **Архитектура:** `arm64-v8a`, `x86_64`.

- **Версия ОС:** Android 7.1+ (на более старых не тестировалось).

- **Совместимость:** Протестировано на огромном количестве устройств, популярных эмуляторах и в виртуальных пространствах.



---

## Известные проблемы и баги
На эмуляторах не работает hookMethod и hookField (если ваш процессор не ARM64), из-за кэширования транслятора. Кроме того Assembly chams так же не будут работать. Возможно позже я решу эту проблему.



---

## Использованные open-source проекты
При создании данного чита использовались наработки и исходный код следующих проектов:

https://github.com/MJx0/AndKittyInjector — для внедрения .so с чамсами.

https://github.com/jmpews/Dobby для тех самых чамсов.

https://github.com/keystone-engine/keystone для записи ASM инструкций

MemoryTools — для поиска и записи значений.

### Обратная связь
Если вы обнаружили баг, или у вас есть предложения по улучшению, можете связаться со мной:

- **Telegram:** `@User5577akaVlad`

- **YouTube:** `@vesaga57`
