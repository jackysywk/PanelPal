# 環境安裝筆記（Windows / 這台機器實測）

這份筆記記錄**為甚麼**環境要這樣架，以及重建的方法。
如果你只想知道怎麼用，看 README 就夠。

## 為甚麼工具鏈放在 `D:\esp32`

專案路徑 `C:\Users\jacky\OneDrive\桌面\Project\ESP-32` 含中文 `桌面`。
**ESP32 的 xtensa 工具鏈（binutils）無法在非 ASCII 路徑下建立或連結檔案**：

```
ld.exe: cannot find ...\xtensa-esp-elf\lib\esp32s3\crt0.o: No such file or directory
Fatal error: can't create ...\桌面\...\t.o: No such file or directory
```

（讀取 `.c` 原始檔可以，寫出 `.o` / 執行檔就不行；8.3 短路徑在 OneDrive 上又被停用。）

所以分工是：

| 東西 | 位置 | 原因 |
|---|---|---|
| PlatformIO core（含 ESP-IDF、工具鏈） | `D:\esp32\core` | 必須 ASCII |
| 建置產物 `build_dir` | `D:\esp32\build` | 必須 ASCII |
| 專案原始碼 | 工作區（中文路徑） | 只被讀取，沒問題 |

`tools/env.ps1` 會自動設好 `PLATFORMIO_CORE_DIR`。

## 為甚麼 PATH 要移除 Git

ESP-IDF 的 CMake 會找到 `C:\Program Files\Git\usr\bin\sh.exe`，
而 `sh.exe` 在受限環境下無法建立 pipe（`Win32 error 5`），
CMake 會死鎖在「Detecting C compiler ABI info」。

`tools/env.ps1` 會把 Git 從 PATH 剔除。本專案用不到 Git。

## 為甚麼用 uv 而不是 pip

本機的 `pip` 在受限環境下載 wheel 時會卡死，但 `urllib` / `uv` 正常。
因此：

* `tools/uv/uv.exe` — 獨立 binary，用來自建 venv 與安裝套件
* PlatformIO 的 IDF venv（`D:\esp32\core\penv\.espidf-6.1.1`）用 uv 預先灌好依賴，
  再寫入 `pio-idf-venv.json`：

  ```json
  {"version": "1.0.0", "python_version": "3.12.3-final.0"}
  ```

  PlatformIO 見到這個檔就不會再去跑 pip。

另外 `framework-espidf` 套件下載會在尾段停住。解法：由
`.cache\downloads\` 內已下載好的 tarball 手動解壓到
`D:\esp32\core\packages\framework-espidf`，再寫 `.piopm`：

```json
{"type": "tool", "name": "framework-espidf", "version": "4.60101.0",
 "spec": {"owner": "platformio", "id": 8103, "name": "framework-espidf",
          "requirements": null, "uri": null}}
```

## 重建步驟（由零開始）

```powershell
# 1. uv
python -c "import urllib.request;urllib.request.urlretrieve('https://github.com/astral-sh/uv/releases/latest/download/uv-x86_64-pc-windows-msvc.zip','tools\uv.zip')"
Expand-Archive tools\uv.zip -DestinationPath tools\uv -Force

# 2. 工作區 venv（bridge / 燒錄用）
tools\uv\uv.exe venv .venv --python 3.12
tools\uv\uv.exe pip install --python .venv\Scripts\python.exe `
    pyserial zstandard esptool pillow platformio

# 3. 工具鏈（ASCII 路徑）
$env:PLATFORMIO_CORE_DIR = 'D:\esp32\core'
.venv\Scripts\pio.exe pkg install -g -p "platformio/framework-espidf@~4.60101.0"
# 卡住就照上面「手動解壓」處理

# 4. IDF 的 Python venv
tools\uv\uv.exe venv D:\esp32\core\penv\.espidf-6.1.1 --python 3.12
tools\uv\uv.exe pip install --python D:\esp32\core\penv\.espidf-6.1.1\Scripts\python.exe `
    "urllib3<2" "cryptography~=46.0.0" "pyparsing>=3.1.0,<4" `
    "idf-component-manager~=3.1" "esp-idf-kconfig~=3.13.0" "pydantic~=2.14.0"
```

## 為甚麼不要用 agent 沙箱去建置

ESP-IDF 用 ninja 驅動，ninja 必須啟動編譯器子進程。
在 DSH 的檔案沙箱內，`ninja` 啟動的任何子進程都會掛住
（連 `hostname.exe` 都會），所以**建置一定要在你自己的一般 PowerShell 視窗跑**：

```powershell
tools\build.ps1
```

## 未來更清爽的做法

把整個專案搬到純 ASCII 路徑（例如 `D:\esp32\ESP-32`），
工具鏈就可以直接放專案內（`.pio-core/`），
不用 `D:\esp32`、不用改 PATH，一切照 PlatformIO 預設。

