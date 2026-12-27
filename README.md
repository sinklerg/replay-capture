# Replay Capture

Replay Capture сохраняет последние секунды или минуты игры в MP4 по нажатию клавиши. Приложение работает в трее, кодирует видео через NVIDIA NVENC и хранит буфер в оперативной памяти.

**[Скачать установщик](https://github.com/sinklerg/replay-capture/releases/latest/download/ReplayCaptureSetup.exe)** · [Портативная версия](https://github.com/sinklerg/replay-capture/releases/latest/download/ReplayCapture.exe) · [Все выпуски](https://github.com/sinklerg/replay-capture/releases)

Для записи нужны Windows 10 или Windows 11 x64 с Media Foundation и видеокарта NVIDIA с драйвером, поддерживающим NVENC API 12.2. Установщик создаёт ярлыки на рабочем столе и в меню «Пуск». Для запуска без установки откройте ReplayCapture.exe.

![Настройки Replay Capture](docs/replay-preview.png)

## Как сохранить первый клип

1. Откройте игру. В списке «Источник» выберите её окно либо весь основной экран.
2. Выберите качество и длительность. До начала записи нажмите на поле «Клавиша сохранения», затем на нужную клавишу или сочетание с Ctrl, Shift или Alt. Также можно нажать среднюю или одну из двух боковых кнопок мыши. Esc отменяет назначение. Клавиша по умолчанию — F8.
3. Переключателями включите системный звук и микрофон. Два ползунка управляют только громкостью в клипе. 0% заглушает источник, 100% оставляет исходный уровень, до 150% можно усилить тихий звук. При усилении громкого сигнала возможны искажения. В клипе оба источника сводятся в одну дорожку AAC.
4. Нажмите «Включить» и сверните окно. Выбранная клавиша сохраняет клип в «Видео → Replay Capture», если папка не изменена. Громкость можно менять во время записи. Новое значение действует с момента изменения. Для остановки и выхода используйте меню в трее.

## Качество записи

| Качество | Максимальная высота | Кадров/с | Целевой битрейт |
|---|---|---|---|
| Экономное | 720p | 30 | 8 Мбит/с |
| Среднее | 1080p | 60 | 25 Мбит/с |
| Высокое (по умолчанию) | 1440p | 60 | 50 Мбит/с |
| Максимум | Как у источника | 60 | 80 Мбит/с |

Для ручной настройки остановите запись и измените разрешение, частоту или битрейт. Включится режим «Своё». Верхний предел битрейта в списке составляет 100 Мбит/с. NVENC использует переменный битрейт. На неподвижном изображении частота кадров и объём данных могут снижаться. При выборе готового профиля программа подбирает лимит ОЗУ по длительности и битрейту. Память выделяется по мере заполнения буфера.

Переключатель «Шумоподавление» применяет [RNNoise 0.1.1](https://github.com/xiph/rnnoise/tree/6cbfd53eb348a8d394e0757b4025c6ded34eb2b6) к микрофону во время сохранения, до смешивания с игрой. Микрофон с фильтром сводится в моно, игра остаётся в стерео. [Лицензия](src/native/vendor/rnnoise/COPYING) включена в ресурс 201 исполняемого файла.

Пока идёт запись, программа проверяет выбранную клавишу и через Windows Raw Input. Одиночная F8 работает и при удержании Shift или Ctrl. Во время экспорта можно поставить ещё один клип в очередь. Его граница определяется моментом нажатия. При выходе приложение завершает оба экспорта.

По умолчанию DXGI захватывает основной экран или видимую часть выбранной игры на мониторе NVIDIA без жёлтой рамки. В клип могут попасть уведомления и другие элементы поверх игры. При переключении с выбранного окна на другое приложение запись видео и звука приостанавливается. Режим «Только окно (с рамкой)» доступен при наличии Windows Graphics Capture в Windows 10 версии 1903 и новее, а также в Windows 11. В этом режиме Windows может показывать жёлтую границу.

Видеокарта кодирует H.264. В оперативной памяти остаются сжатые кадры и PCM, при выходе буфер очищается. Лимит относится к буферу. Драйвер, интерфейс и экспорт требуют дополнительной памяти. Клип начинается с ключевого кадра, поэтому длительность может отличаться примерно на секунду. При заполнении лимита старые кадры вытесняются раньше. Настройка «Запуск с Windows» возобновляет захват основного экрана при входе. Для отдельной игры после входа нужно выбрать её окно.

## Сборка приложения

В x64 Developer PowerShell для Visual Studio 2022 с MSVC, Windows SDK 10.0.26100 и NSIS 3 в PATH выполните из корня репозитория

```powershell
./src/native/build.ps1
```

Файлы ReplayCapture.exe и ReplayCaptureSetup.exe появятся в `publish/native`. Приложению не нужны .NET и FFmpeg. Использованы адаптированные заголовки [wcap](https://github.com/mmozeiko/wcap/tree/aa25ccb806d7a6e1c0bfdcca863aabcd8e9badfa) и [NVENC](https://github.com/FFmpeg/nv-codec-headers/tree/n12.2.72.0). Условия использования сохранены в [src/native/vendor](src/native/vendor).

Для проверки на машине с NVENC запустите `./build.ps1 -Test` из `src/native`. Тест кодирует синтетические кадры 1440p60, измеряет подавление шума и сохраняет MP4 с AAC в `.build/native-obj`.

## Earlier .NET CLI prototype

- bounded rolling segment store
- atomic segment commits
- retention by time and disk quota
- restart-safe segment metadata in filenames
- manifest export for the selected replay window
- FFmpeg concat assembler for container-aware `-c copy` export
- NVENC capability probe exposed through the CLI
- experimental desktop capture through FFmpeg `gdigrab` and NVENC

The manifest remains available for diagnostics. Media export uses FFmpeg's concat demuxer and stream copy, so the segments must use compatible codecs and container settings.

The CLI capture command uses `gdigrab` to capture the full desktop.

### Build the CLI prototype with .NET 10

```powershell
dotnet build .\ReplayCapture.slnx
dotnet run --project .\src\ReplayCapture.Cli -- simulate
dotnet run --project .\src\ReplayCapture.Cli -- probe path\to\ffmpeg.exe
dotnet run --project .\src\ReplayCapture.Cli -- capture path\to\ffmpeg.exe 8
dotnet run --project .\tests\ReplayCapture.Core.Tests
```

## Product decision

The initial target is Windows 10/11 with NVIDIA hardware encoding. The design keeps capture, encoding, audio, storage, and UI behind separate boundaries so Intel and AMD encoders can be added later.
