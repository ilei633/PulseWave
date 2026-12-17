# PulseWave v2.0 — Кроссплатформенный аудио-визуализатор и мини-виджет (C++20)

Лёгкое нативное приложение на **C++20**: захватывает системный звук в реальном времени (включая **Яндекс Музыку** в браузере или десктопном клиенте), показывает информацию о текущем треке, обложку и интерактивные элементы управления в чистом матовом студийном интерфейсе.

- **Дизайн-референс в Figma:** [PulseWave v2.0 — UI Redesign Reference](https://www.figma.com/design/ajKzYQU7m9T6BNgvhQ1E16)

## Что нового в v2.0

- **Переработанный интерфейс и честное скругление углов**: матовая палитра Studio Dark, векторные иконки и настоящие прозрачные скруглённые углы окна (`UpdateLayeredWindow` + `Direct2D` без квадратных углов фона).
- **Фильтр Discord и голоса (`Только музыка`, включён по умолчанию)**: визуализатор работает строго по активным музыкальным плеерам (`Яндекс Музыка`, `Spotify`, `AIMP`, `foobar2000`, `VLC` или браузер во время воспроизведения через SMTC) и отсекает голос из Discord / Teams / Telegram / OBS, игры и системное прослушивание микрофона через `IAudioSessionManager2` (на Windows 11 / 10 21H2+ также задействует изоляцию процесса `VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK`), а при желании отключается в меню ⚙️ или трее.
- **Интерактивная перемотка (Seekbar)**: клик или перетаскивание по шкале времени перематывает трек с превью времени.
- **Управление громкостью и аудиовыходом**: слайдер громкости, кнопка Mute (`M`), колесо мыши над окном и выпадающий выбор устройства вывода звука.
- **Плавные анимации и умная Мини-плитка (`84×94` → `340×94`)**: окно плавно появляется при запуске (`460×258`) и открытии из трея; если уменьшить окно за края или нажать `C`, оно сворачивается в компактный квадратик с обложкой и названием снизу, а при наведении курсора плавно выдвигается в сторону (с учётом края экрана!), открывая перемотку, громкость, кнопки треков и микро-спектр. Перетаскивание за любую свободную область работает плавно без авто-сброса и прилипания Windows Aero Snap у края монитора.
- **Выпадающее меню настроек**: 5 тем (`Яндекс`, `Графит`, `Обложка`, `Лёд`, `Изумруд`), переключатели закрепления поверх окон и сворачивания в трей.
- **Кроссплатформенность (Windows / Linux / macOS)**: единое переносимое ядро `pulse_core` и раскладка `ui_layout`, нативный Direct2D/WASAPI/SMTC бэкенд под Windows и SDL2/OpenGL бэкенд с PulseAudio/PipeWire + MPRIS2 (Linux) и CoreAudio/Apple Music (macOS).

## Горячие клавиши

| Клавиша | Действие |
|---|---|
| `1` / `2` / `3` / `4` | Режим визуализации (`Спектр`, `Волна`, `Кольцо`, `Зеркало`) |
| `T` | Сменить цветовую тему |
| `Space` | Play / Pause |
| `Left` / `Right` | Предыдущий / следующий трек |
| `M` | Выключить / включить звук |
| `Колесо мыши` | Изменить громкость (±4%) |
| `P` | Закрепить поверх всех окон |
| `C` | Переключить **Studio Card** ↔ **Мини-плитка** |
| `Esc` | Закрыть меню или свернуть в трей |

## Сборка и тестирование

### Windows (Visual Studio 2022/2026 + Windows 10/11 SDK)

```powershell
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
.\build\Release\PulseWave.exe
```

*(По умолчанию `PULSE_STATIC_RUNTIME=ON` — собирается автономный `.exe` со статическим `/MT` без зависимостей от VC++ Redistributable.)*

### Linux (Ubuntu / Debian / PipeWire или PulseAudio)

```bash
sudo apt install cmake g++ pkg-config libsdl2-dev libsdl2-ttf-dev libpulse-dev libgl1-mesa-dev playerctl
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/PulseWave
```

### macOS (Homebrew)

```bash
brew install cmake sdl2 sdl2_ttf
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/PulseWave
```

## Как настроить или улучшить под себя

- **Темы оформления**: `builtin_themes()` в [src/core/themes.cpp](src/core/themes.cpp).
- **Макет, размеры кнопок и областей**: [src/core/ui_layout.cpp](src/core/ui_layout.cpp).
- **Число полос, размер БПФ, диапазон частот**: `AnalyzerConfig` в [src/core/audio_analyzer.hpp](src/core/audio_analyzer.hpp).
- **Приоритет медиаплееров**: `select_preferred_session()` в [src/core/media_session_logic.cpp](src/core/media_session_logic.cpp).

## Лицензия

[MIT](LICENSE) — можно свободно форкать, изменять и улучшать.
