# Secure Wipe Tool

![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)
![CMake](https://img.shields.io/badge/CMake-3.21%2B-064F8C?logo=cmake&logoColor=white)
![Platform](https://img.shields.io/badge/Platform-Linux%20%7C%20Windows-4A5568)

Настольное приложение на C++20 для перезаписи и безвозвратного удаления файлов и каталогов под **Linux** и **Windows**.

---

## Возможности

- **Удобный выбор целей** — мультивыбор файлов и папок через нативные системные диалоги (`IFileOpenDialog` на Windows, `zenity` / `kdialog` на Linux) и **Drag & Drop** прямо в окно.
- **Гибкие профили перезаписи** — от быстрого 1-проходного до многопроходных схем с финальным обнулением и опциональной верификацией по `SHA-256`.
- **Режим Dry-Run** — полный прогон сканирования, проверок безопасности и обнаружения NTFS ADS без модификации файлов.
- **Защита от ошибок** — встроенный `PathGuard` блокирует корневые и системные каталоги, а перед боевым запуском выводится сводка целей с обязательным подтверждением.
- **Безопасная работа с памятью и RNG** — системный CSPRNG (`BCryptGenRandom` на Windows, `getrandom` / `/dev/urandom` на Linux) и гарантированное зануление рабочих буферов (`SecureZeroMemory` / `explicit_bzero`).
- **Асинхронный движок** — операции выполняются в выделенном `std::jthread` с прогрессом по текущему файлу и общему объёму, детализацией статусов (`Ожидает`, `Перезапись`, `Удалено`, `Пропущено`, `Ошибка`) и отменой между блоками через `std::stop_token`.

### Профили перезаписи

| Профиль | Проходы | Назначение |
| --- | --- | --- |
| `SingleRandom` | 1× CSPRNG | Быстрая однопроходная перезапись |
| `RandomAndZero` | 1× CSPRNG → `0x00` | Базовый профиль по умолчанию |
| `DoD522022M` | `0x00` → `0xFF` → CSPRNG | Классическая 3-проходная схема |
| `MultiRandomZero` | 3× CSPRNG → `0x00` | Многократная перезапись с финальным обнулением |

### Платформенные механизмы

- **Linux:** предварительная проверка `lstat`, открытие через `O_RDWR | O_NOFOLLOW | O_CLOEXEC`, сверка `fstat` (`S_ISREG`, `st_dev`/`st_ino`) против атак по симлинкам, поблочная запись с `fdatasync`/`fsync`, усечение (`ftruncate`), переименование в случайное имя, `unlink` и `fsync` родительского каталога.
- **Windows:** поддержка Unicode и длинных путей (`\\?\`), `CreateFileW` с `FILE_FLAG_OPEN_REPARSE_POINT` и проверкой `GetFileInformationByHandle`, снятие атрибута `Read-Only`, перечисление, перезапись и удаление альтернативных потоков данных (**NTFS ADS** через `FindFirstStreamW`/`FindNextStreamW`), `FlushFileBuffers`, случайное переименование (`MoveFileExW`) и `DeleteFileW`.

---

## Архитектура

Логика затирания полностью отделена от графического слоя и собирается в статическую библиотеку `swcore`. Интерфейс построен на **Dear ImGui + GLFW + OpenGL 3** и получает события от рабочего потока через потокобезопасную очередь и `glfwPostEmptyEvent()`.

```text
Secure-Wipe-Tool/
├── CMakeLists.txt
├── include/swcore/
│   ├── csprng.hpp            # Системный CSPRNG
│   ├── path_guard.hpp        # Блокировка системных и корневых путей
│   ├── platform_ops.hpp      # Платформенный интерфейс операций с ФС
│   ├── secure_buffer.hpp     # RAII-буфер с гарантированной очисткой памяти
│   ├── sha256.hpp            # Потоковый SHA-256 для верификации
│   ├── types.hpp             # Профили, опции, структуры событий
│   └── wipe_engine.hpp       # Обход дерева и движок затирания
├── src/
│   ├── core/                 # Реализация swcore (platform_linux.cpp / platform_win.cpp)
│   └── gui/                  # Интерфейс Dear ImGui + GLFW и нативные диалоги
└── tests/                    # Модульные и интеграционные тесты swcore (Catch2)
```

---

## Сборка

### Требования

- Компилятор C++20: **GCC 12+**, **Clang 15+** или **MSVC 2022**
- **CMake 3.21+**
- **OpenGL** (на Windows входит в SDK; на Linux — `libgl-dev` и заголовки X11/Wayland либо пакет `libglfw3-dev`)
- `GLFW 3.4`, `Dear ImGui` и `Catch2 v3` подхватываются из системы или автоматически загружаются через `FetchContent`

### Linux

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

Сборка ядра и тестов с `AddressSanitizer` и `UndefinedBehaviorSanitizer`:

```bash
cmake -S . -B build-asan \
  -DCMAKE_BUILD_TYPE=Debug \
  -DSWT_BUILD_GUI=OFF \
  -DSWT_ENABLE_SANITIZERS=ON
cmake --build build-asan --parallel
ctest --test-dir build-asan --output-on-failure
```

> Для системных файловых диалогов на Linux используются `zenity` или `kdialog`. Drag & Drop работает независимо от их наличия.

### Windows (MSVC)

Сборка автономного `secure-wipe-tool.exe` без сторонних DLL:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DSWT_STATIC_RUNTIME=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

Сборка ядра и тестов с `AddressSanitizer`:

```powershell
cmake -S . -B build-asan -G "Visual Studio 17 2022" -A x64 `
  -DSWT_BUILD_GUI=OFF `
  -DSWT_ENABLE_SANITIZERS=ON
cmake --build build-asan --config Debug --parallel
ctest --test-dir build-asan -C Debug --output-on-failure
```

### Опции CMake

| Опция | По умолчанию | Описание |
| --- | --- | --- |
| `SWT_BUILD_GUI` | `ON` | Сборка настольного GUI-приложения |
| `SWT_BUILD_TESTS` | `ON` | Сборка модульных и интеграционных тестов `swcore_tests` |
| `SWT_ENABLE_SANITIZERS` | `OFF` | Включение `ASan`/`UBSan` (или `ASan` на MSVC) для `swcore` и тестов |
| `SWT_STATIC_RUNTIME` | `ON` | Статическая линковка CRT на Windows для одного автономного `.exe` |

---

## Технические ограничения

Перезапись на уровне файловой системы имеет фундаментальные ограничения на современных носителях и ФС:

- **SSD и NVMe (wear-leveling и over-provisioning)** — контроллер FTL перенаправляет перезапись логических блоков в другие физические страницы, поэтому прежние данные могут оставаться в резервной области или переназначенных секторах до сборки мусора или команд уровня контроллера (`ATA Secure Erase`, `NVMe Format` / `Sanitize`). Для надёжной защиты на SSD рекомендуется полнодисковое шифрование с последующим уничтожением ключей.
- **Copy-on-Write файловые системы (Btrfs, ZFS, APFS)** — модификация файла выделяет новые экстенты вместо перезаписи старых блоков на месте.
- **Снапшоты и теневые копии** — снимки Btrfs/ZFS/LVM и теневые копии Windows (VSS) сохраняют прежние версии данных независимо от перезаписи в активной файловой системе.
- **Журналирование** — журналы метаданных и данных (например, ext4 `data=journal`, журнал NTFS) могут временно удерживать имена и фрагменты содержимого файлов до циклической перезаписи журнала.
- **Внешние копии** — жёсткие ссылки, резервные копии, клиенты облачной синхронизации и файлы подкачки/гибернации не затрагиваются при затирании исходного файла.
