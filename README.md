# Project Report — WinShell

## Title and course information
**Project:** WinShell — Windows C Shell  
**Catalog project:** No. 24, Advanced Unix Shell (Windows-native adaptation)  
**Course:** Systems Programming  
**Team:** Add the names, IDs, and individual responsibilities of all team members before submission.

## 1. Project overview
WinShell is a command-line interpreter that accepts user commands, launches external programs, connects commands through pipes, redirects standard input/output, expands environment variables, and provides built-in commands. A separate GUI client maintains a persistent connection to the same shell executable through redirected standard-input/output pipes, preserving working-directory and environment changes across GUI commands.

## 2. Scope and requirements

| Requirement | Implementation |
|---|---|
| Execute external commands | `CreateProcessA` |
| Pipes | Windows anonymous pipes between pipeline stages |
| Input redirection | `< file` |
| Output redirection | `> file` and `>> file` |
| Environment variables | `%NAME%` and `$NAME`; `set` and `unset` |
| Built-in commands | `help`, `exit`, `cd`, `pwd`, `echo`, `set`, `unset`, `cls` |
| Signal/control handling | Ctrl+C, Ctrl+Break, and close-event handler for the interactive loop |
| Process management | Wait for foreground processes; optional basic background launch with `&` |
| Command chaining | Top-level semicolon-separated commands execute sequentially |
| Command substitution | `$(command)` runs a child WinShell process and inserts captured standard output |
| Shell scripting | `source SCRIPT_FILE` executes a text file line by line |
| Persistent GUI session | GUI communicates with one long-running `winshell.exe --server` process over anonymous pipes |
| GUI | Win32 GUI sends commands to the persistent shell process and displays streamed output |

Quality requirements include clear errors, bounded input buffers, a documented build, and repeatable smoke tests. Assumptions: Windows 10/11, MSYS2 UCRT64 GCC, and ordinary desktop permissions. The implementation is a Windows adaptation, not a POSIX shell.

## 3. Design and architecture

### Data flow

```text
User input
   |
   v
Lexer / parser ---- syntax validation
   |
   v
Command[] representation
   |
   +---- Built-in dispatcher (cd, set, pwd, ...)
   |
   v
Process launcher (CreateProcessA)
   |
   +---- anonymous pipes between stages
   +---- input/output file handles for redirection
   |
   v
Wait / collect exit status
```

### Main data structure
Each `Command` stores a bounded argument vector (`argv` and `argc`), an optional input filename, an optional output filename, and an append flag. A pipeline is an array of up to 16 `Command` structures.

### Key algorithms
- The lexer accumulates tokens while tracking single- or double-quote state.
- Variable expansion recognizes `%NAME%` and `$NAME` and retrieves values through the Windows environment API.
- The pipeline launcher creates anonymous pipes, duplicates only the required pipe ends as inheritable child handles, and passes them through `STARTUPINFOA` standard-handle fields.
- `CreateProcessA` launches each external stage. Foreground mode waits for each launched process; background mode returns after launch.

## 4. Implementation details
- Language: C11.
- Platform API: Win32 (`CreateProcessA`, `CreatePipe`, `DuplicateHandle`, `CreateFileA`, `SetCurrentDirectoryA`, `GetEnvironmentVariableA`, `SetEnvironmentVariableA`, console control handler).
- Build: MinGW-w64 GCC via MSYS2 UCRT64.
- GUI: Win32 window, edit controls, button, and a child process that invokes the shell executable.
- No external runtime library is required beyond Windows system libraries.

## 5. GUI operation
The GUI provides a command input field, a Run button, a multiline output area, a status line, a command-history dropdown, a Clear Output control, and a dark/light theme toggle. It starts the actual `winshell.exe --server` process once and keeps it alive. The GUI writes each command to the child standard-input pipe and a reader thread forwards standard output/error from the child pipe into the output control. This preserves shell state, including `cd` and `set`, between GUI submissions. It is connected to the real shell implementation, not a mockup.

## 6. Testing plan and results
Run `tests\\run_tests.bat` after building. The script covers:

| Test | Expected result |
|---|---|
| `help` | Built-in usage text appears |
| `%WINDIR%` expansion | Windows directory value appears |
| `>` redirection | `test_output.txt` is created |
| `>>` redirection | A second line is appended |
| `cmd /c echo ... | findstr ...` | The matching pipeline text appears |
| `echo one; echo two` | Both outputs appear in order |
| `echo user=$(whoami)` | The current user appears in the command output |
| `source examples/demo.wsh` | Each script command executes in order |
| GUI `cd` then `pwd` | The second command shows the directory selected by the first |

**Actual results:** Fill this table after running the tests on the submission machine. Do not claim tests passed until the output has been checked. Also manually test malformed quotes, missing input files, invalid executable names, Ctrl+C, paths with spaces, and a longer pipeline.

## 7. Build and run
Follow `README.md`. In brief, compile `src/shell.c` to `winshell.exe`, compile `src/gui.c` to `winshell_gui.exe`, keep both executables in the project root, then launch either executable.

## 8. Known limitations and future work
Current limitations: not POSIX-compatible; no full shell grammar, wildcard expansion, `&&`/`||`, full job control, or built-ins as pipeline stages. Command substitution is limited to `$(...)` and captured standard output. Script execution is line-by-line and does not include conditionals, loops, or functions. Background process tracking remains basic. Future work: process/job table, wildcard expansion, parser AST, richer scripting, and broader automated tests.

## 9. Team contribution table

| Team member | Student ID | Assigned code section |
|---|---:|---|
| Omar Ali | 692400298 | `src/shell.c` — token helpers, environment expansion, lexer and parser |
| Karim Mahmoud | 692400310 | `src/shell.c` — `main`, application entry point, interactive/server integration |
| Youssef Raed | 692400308 | `src/shell.c` — process command-line construction, CMD fallback and pipelines |
| Moataz Walid | 692400303 | `src/shell.c` — built-in command implementation |
| Mohamed Abdelhamid | 692400313 | `src/shell.c` — input/output redirection handles |
| Basmallah Hossam | 692400342 | `src/shell.c` — console control handling, command history and interactive input |
| Marvy Sobhy | 692400322 | `src/gui.c` — GUI layout, themes and window/message handling |
| Retaj Adel | 692400353 | `src/gui.c` — persistent shell server communication, pipes and command dispatch |
| Malk Baligh | 692400136 | `src/shell.c` — command substitution, command chaining and script execution |

Each source file contains matching `#Name` section comments above the assigned implementation area. These comments identify contribution ownership and do not change program behavior. Team members should review and test their assigned section and coordinate integration through the team lead.

## 10. References
- Systems Programming Project Catalog, Project 24: Advanced Unix Shell; general deliverables and GUI requirements.
- Microsoft Win32 API documentation: `CreateProcess`, `CreatePipe`, `DuplicateHandle`, `CreateFile`, and console control handlers.
