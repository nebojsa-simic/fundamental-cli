# fundamental-cli

A command-line interface built with the [fundamental](https://github.com/nebojsa-simic/fundamental) library.

## Features

- **Zero stdlib runtime dependencies** - Uses only fundamental library
- **Line-buffered console output** - Efficient output with 512-byte buffer
- **Cross-platform** - Works on Windows and POSIX systems
- **Command-based architecture** - Easy to extend with new commands

## Installation

Pre-built binaries are published with every release. Download the binary for your platform into the current directory.

### Windows

```powershell
curl.exe -L https://github.com/nebojsa-simic/fundamental-cli/releases/latest/download/fun-windows-amd64.exe -o fun.exe
```

### Linux

```bash
curl -L https://github.com/nebojsa-simic/fundamental-cli/releases/latest/download/fun-linux-amd64 -o fun && chmod +x fun
```

### Verify the download (optional)

Each release publishes a `.sha256` file next to each binary. Download it and compare the SHA-256 digest with the file you downloaded.

Windows (PowerShell):

```powershell
curl.exe -L https://github.com/nebojsa-simic/fundamental-cli/releases/latest/download/fun-windows-amd64.exe.sha256 -o fun-windows-amd64.exe.sha256
$expected = (Get-Content .\fun-windows-amd64.exe.sha256 -Raw).Trim().Split()[0].ToLower()
$actual = (Get-FileHash .\fun.exe -Algorithm SHA256).Hash.ToLower()
if ($actual -eq $expected) { "SHA-256 OK" } else { throw "SHA-256 mismatch for fun.exe" }
```

Linux:

```bash
curl -L https://github.com/nebojsa-simic/fundamental-cli/releases/latest/download/fun-linux-amd64.sha256 -o fun-linux-amd64.sha256
expected="$(cut -d' ' -f1 fun-linux-amd64.sha256)"
actual="$(sha256sum fun | cut -d' ' -f1)"
if [ "$actual" = "$expected" ]; then echo "SHA-256 OK"; else echo "SHA-256 mismatch for fun" >&2; exit 1; fi
```

### Pin a version

`releases/latest/download/<asset>` always resolves to the newest release. To install a specific version, use the tagged URL form `releases/download/vX.Y.Z/<asset>` with the release tag, for example `v0.3.2`:

Windows:

```powershell
curl.exe -L https://github.com/nebojsa-simic/fundamental-cli/releases/download/v0.3.2/fun-windows-amd64.exe -o fun.exe
```

Linux:

```bash
curl -L https://github.com/nebojsa-simic/fundamental-cli/releases/download/v0.3.2/fun-linux-amd64 -o fun && chmod +x fun
```

The matching `.sha256` files are published under the same tagged URL; replace `latest/download` with `download/v0.3.2` in the verification commands above.

## Quick Start

Run these commands from the directory that contains the downloaded `fun` binary.

Windows:

```powershell
.\fun.exe init
.\fun.exe build
.\fun.exe test
```

Linux:

```bash
./fun init
./fun build
./fun test
```

`fun init` scaffolds a project in the current directory and vendors the fundamental library. `fun build` builds the project for the current platform. `fun test` discovers and runs tests under `tests/`.

## For coding agents

```text
# For coding agents: install fun into the current directory, verify its SHA-256 checksum, then scaffold, build and test a project.
# Run the commands for the current platform from the directory where fun should live.

# Windows (PowerShell)
curl.exe -L https://github.com/nebojsa-simic/fundamental-cli/releases/latest/download/fun-windows-amd64.exe -o fun.exe
curl.exe -L https://github.com/nebojsa-simic/fundamental-cli/releases/latest/download/fun-windows-amd64.exe.sha256 -o fun-windows-amd64.exe.sha256
$expected = (Get-Content .\fun-windows-amd64.exe.sha256 -Raw).Trim().Split()[0].ToLower()
$actual = (Get-FileHash .\fun.exe -Algorithm SHA256).Hash.ToLower()
if ($actual -ne $expected) { throw "SHA-256 mismatch for fun.exe" }
Remove-Item .\fun-windows-amd64.exe.sha256
.\fun.exe init
.\fun.exe build
.\fun.exe test

# Linux
curl -L https://github.com/nebojsa-simic/fundamental-cli/releases/latest/download/fun-linux-amd64 -o fun && chmod +x fun
curl -L https://github.com/nebojsa-simic/fundamental-cli/releases/latest/download/fun-linux-amd64.sha256 -o fun-linux-amd64.sha256
expected="$(cut -d' ' -f1 fun-linux-amd64.sha256)"
actual="$(sha256sum fun | cut -d' ' -f1)"
if [ "$actual" != "$expected" ]; then echo "SHA-256 mismatch for fun" >&2; exit 1; fi
rm fun-linux-amd64.sha256
./fun init
./fun build
./fun test
```

## Usage

Windows:

```powershell
.\fun.exe --help
.\fun.exe help
.\fun.exe --version
.\fun.exe version
```

Linux:

```bash
./fun --help
./fun help
./fun --version
./fun version
```

## Build from source

Most users should use the Installation section above. Build from source only if you want to build `fun` yourself.

### Windows

```batch
.\build-windows-amd64.bat
```

### Linux

```bash
./build-linux-amd64.sh
```

The build scripts produce `build/fun-windows-amd64.exe` on Windows and `build/fun-linux-amd64` on Linux.

## Adding Commands

1. Create command files in the `src/commands/` directory:
   - `cmd_yourcommand.h`
   - `cmd_yourcommand.c`

2. Implement the execute function:
```c
int cmd_yourcommand_execute(int argc, const char **argv) {
    fun_console_write_line("Your command output");
    return 0;
}
```

3. Register the command in `src/main.c`:
```c
cli_register((Command){
    .name = "yourcommand",
    .description = "Description of your command",
    .execute = cmd_yourcommand_execute
});
```

4. Add the new source file to the compiler invocations in `build-windows-amd64.bat` and `build-linux-amd64.sh`.

## Architecture

```
fundamental-cli/
├── src/
│   ├── main.c          # Entry point and command registration
│   ├── cli/            # CLI runtime
│   ├── commands/       # Command implementations (cmd_<name>.c/.h)
│   ├── build/          # Build subsystem
│   ├── fun/            # CLI-local helpers and vendoring
│   ├── package/        # fun.ini manifest and dependency management
│   ├── test/           # Test discovery and runner
│   └── tokenizer/      # C source tokenizer
├── arch/               # Platform-specific implementations
├── include/            # Public headers
├── vendor/
│   └── fundamental/    # Vendored fundamental library
├── docs/
│   └── release.md      # Release runbook
├── fun.ini             # Package manifest and version source
├── build-windows-amd64.bat
├── build-linux-amd64.sh
├── smoke-test-*.bat/sh # End-to-end smoke tests
└── test-windows-amd64.bat
```

## License

Same license as fundamental library.
