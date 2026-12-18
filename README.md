# PulseWave v2.3 — Кроссплатформенный аудио-визуализатор и мини-виджет (C++20)

Лёгкое нативное приложение на **C++20**: захватывает системный звук в реальном времени (включая **Яндекс Музыку** в браузере или десктопном клиенте), показывает информацию о текущем треке, обложку и интерактивные элементы управления в чистом матовом студийном интерфейсе.

- **Дизайн-референс в Figma:** [PulseWave v2.0 — UI Redesign Reference](https://www.figma.com/design/ajKzYQU7m9T6BNgvhQ1E16)

## Что нового в v2.3

- **Сохранение настроек, позиции и автозапуск**: выбранная тема, режим визуализации, формат окна, прозрачность, позиция на экране и параметры звука сохраняются в `%APPDATA%\PulseWave\config.ini` (Windows) и `$XDG_CONFIG_HOME/PulseWave/config.conf` / `~/.config/PulseWave/config.conf` (Linux/macOS); на Windows доступен автозапуск вместе с системой через пользовательский ключ `HKCU\...\Run` (без прав администратора).
- **Изоляция громкости только для плеера (`ISimpleAudioVolume`)**: ползунок и `Mute` управляют громкостью активного музыкального плеера по его PID, не затрагивая громкость **Discord**, микрофона и игр; при отсутствии активного плеера системная громкость также остаётся нетронутой. При желании переключается обратно в настройках (`Звук и ПК`) или меню трея.
- **6 режимов визуализации (`1–6`)**: к `Спектр`, `Волна`, `Круг` и `Зерк.` добавлены **Искры** (реактивные частицы от басов и ритма) и **Аура** (гармонические кольца и лента).
- **Ультракомпактная полоса (`360×44`, `TaskbarStrip`)**: третий формат окна рядом со `StudioCard` (`460×258`) и умной `Мини-плиткой` (`84×94` → `340×94`) — обложка, бегущая строка трека, микро-спектр и кнопки управления в одну компактную полосу.
- **Глобальные клавиши HUD и режим «клик-сквозь» (Windows)**: управление треками, скрытием виджета и прозрачным режимом поверх игр (`WS_EX_TRANSPARENT`) работает прямо из полноэкранных игр и браузера (`Ctrl+Alt+Space`, `Ctrl+Alt+Left/Right`, `Ctrl+Alt+H`, `Ctrl+Alt+O`), плюс выход через трей или горячую клавишу.
- **Бегущая строка и прозрачность карточки (`98%` / `80%` / `62%`)**: длинные названия и имена исполнителей плавно прокручиваются внутри поля, а обновлённое двухвкладочное меню ⚙️ (`Внешний вид` | `Звук и ПК`) объединяет темы, режим окна, прозрачность и системные переключатели.

## Основные возможности v2.0–v2.2

- **Фильтр Discord и голоса (`Только музыка`, включён по умолчанию)**: визуализатор работает строго по активным музыкальным плеерам (`Яндекс Музыка`, `Spotify`, `AIMP`, `foobar2000`, `VLC` или браузер во время воспроизведения через SMTC) и отсекает голос из Discord / Teams / Telegram / OBS через `IAudioSessionManager2` (на Windows 11 / 10 21H2+ также с изоляцией `VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK`).
- **Настоящее скругление и плавные анимации**: `UpdateLayeredWindow` + `Direct2D` под Windows без квадратных углов фона, интерактивный `Seekbar`, выпадающий выбор устройства вывода звука и плавное появление.
- **Кроссплатформенность (Windows / Linux / macOS)**: переносимое ядро `pulse_core` и `ui_layout`, нативный Direct2D/WASAPI/SMTC бэкенд под Windows и SDL2/OpenGL с PulseAudio/PipeWire + MPRIS2 (Linux) и CoreAudio/Apple Music (macOS).

## Горячие клавиши

| Клавиша | Область | Действие |
|---|---|---|
| `1` – `6` | В окне | Режим визуализации (`Спектр`, `Волна`, `Круг`, `Зерк.`, `Искры`, `Аура`) |
| `T` | В окне | Сменить цветовую тему |
| `Space` | В окне | Play / Pause |
| `Left` / `Right` | В окне | Предыдущий / следующий трек |
| `M` | В окне | Выключить / включить звук |
| `Колесо мыши` | Над окном | Изменить громкость (±4%) |
| `P` | В окне | Закрепить поверх всех окон |
| `C` | В окне | Цикл режимов окна (**Карточка** → **Мини-плитка** → **Полоска**) |
| `Esc` | В окне | Закрыть меню или свернуть/выйти |
| `Ctrl+Alt+Space` | Глобально (Win) | Play / Pause из любой программы/игры |
| `Ctrl+Alt+Left` / `Right` | Глобально (Win) | Предыдущий / следующий трек |
| `Ctrl+Alt+H` | Глобально (Win) | Показать / скрыть виджет |
| `Ctrl+Alt+O` | Глобально (Win) | Включить / выключить «клик-сквозь» HUD |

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

- **Конфиг по умолчанию и бегущая строка**: `AppConfig` и `compute_marquee_offset()` в [src/core/app_config.hpp](src/core/app_config.hpp).
- **Темы оформления**: `builtin_themes()` в [src/core/themes.cpp](src/core/themes.cpp).
- **Макет, размеры кнопок и областей**: [src/core/ui_layout.cpp](src/core/ui_layout.cpp).
- **Число полос, размер БПФ, диапазон частот**: `AnalyzerConfig` в [src/core/audio_analyzer.hpp](src/core/audio_analyzer.hpp).
- **Приоритет медиаплееров**: `select_preferred_session()` в [src/core/media_session_logic.cpp](src/core/media_session_logic.cpp).

## Лицензия

[MIT](LICENSE) — можно свободно форкать, изменять и улучшать.
