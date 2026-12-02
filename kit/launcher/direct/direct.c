// The game's second program (3.11): "<stem>-direct.exe" beside "<stem>.exe" starts it with --direct,
// straight into the game ("Play" at once, the session first), for the players who want no setup screen
// and for Steam or a games library (Playnite, LaunchBox). Its own arguments follow --direct.
//
// It waits until the game and every program the game started are gone (a job object: the game started
// again by "Restart to apply" is still the game), so that Steam counts the time played; the installer of
// an update and another game started from "Other games" leave the job (dl_app.c, dl_menu.c), so that the
// update can write over this file. Its exit code is the game's.
//
// Built apart from the game, with the game's icon (make_installer.ps1 builds it when it makes the
// installer):
//   clang -O2 -municode -mwindows launcher\direct\direct.c app_res.o -o build\<stem>-direct.exe
// No DarkLauncher code and no project.h: the game's name is its own without "-direct".
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wchar.h>

static int fail(const wchar_t *what, const wchar_t *path) {
  wchar_t msg[MAX_PATH + 128];
  _snwprintf(msg, sizeof msg / sizeof *msg, L"%ls\n%ls", what, path);
  msg[sizeof msg / sizeof *msg - 1] = 0;
  MessageBoxW(NULL, msg, L"DarkLauncher", MB_ICONERROR);
  return 1;
}

// the command line after the program's own name (quoted or not)
static const wchar_t *args_after_name(const wchar_t *c) {
  if (*c == L'"') {
    c++;
    while (*c && *c != L'"') c++;
    if (*c) c++;
  } else {
    while (*c && *c != L' ' && *c != L'\t') c++;
  }
  while (*c == L' ' || *c == L'\t') c++;
  return c;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR line, int show) {
  (void)inst; (void)prev; (void)line; (void)show;
  wchar_t game[MAX_PATH];
  DWORD n = GetModuleFileNameW(NULL, game, MAX_PATH);
  if (!n || n >= MAX_PATH) return 1;
  // "...\<stem>-direct.exe" -> "...\<stem>.exe"
  static const wchar_t tail[] = L"-direct.exe";
  size_t len = wcslen(game), tl = wcslen(tail);
  if (len <= tl || _wcsicmp(game + len - tl, tail)) return fail(L"This program must be named <game>-direct.exe, beside the game:", game);
  wcscpy(game + len - tl, L".exe");
  if (GetFileAttributesW(game) == INVALID_FILE_ATTRIBUTES) return fail(L"The game was not found:", game);
  wchar_t dir[MAX_PATH];
  wcscpy(dir, game);
  wchar_t *slash = wcsrchr(dir, L'\\');
  if (slash) *slash = 0;

  const wchar_t *rest = args_after_name(GetCommandLineW());
  size_t cn = wcslen(game) + wcslen(rest) + 16;
  wchar_t *cmd = HeapAlloc(GetProcessHeap(), 0, cn * sizeof *cmd);
  if (!cmd) return 1;
  _snwprintf(cmd, cn, L"\"%ls\" --direct%ls%ls", game, *rest ? L" " : L"", rest);
  cmd[cn - 1] = 0;

  // the job: told when its last program ends; programs may leave it (CREATE_BREAKAWAY_FROM_JOB)
  HANDLE job = CreateJobObjectW(NULL, NULL);
  HANDLE port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 1);
  if (job) {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim = {0};
    lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_BREAKAWAY_OK;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof lim);
    if (port) {
      JOBOBJECT_ASSOCIATE_COMPLETION_PORT link = {job, port};
      if (!SetInformationJobObject(job, JobObjectAssociateCompletionPortInformation, &link, sizeof link)) { CloseHandle(port); port = NULL; }
    }
  }
  // the game's output where this program's goes (a log file, a terminal), when it has one
  STARTUPINFOW si = {sizeof si};
  HANDLE std[3] = {GetStdHandle(STD_INPUT_HANDLE), GetStdHandle(STD_OUTPUT_HANDLE), GetStdHandle(STD_ERROR_HANDLE)};
  BOOL inherit = FALSE;
  for (int k = 0; k < 3; k++)
    if (std[k] && std[k] != INVALID_HANDLE_VALUE && SetHandleInformation(std[k], HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT)) inherit = TRUE;
  if (inherit) {
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = std[0];
    si.hStdOutput = std[1];
    si.hStdError = std[2];
  }
  PROCESS_INFORMATION pi;
  if (!CreateProcessW(game, cmd, NULL, NULL, inherit, CREATE_SUSPENDED, NULL, dir, &si, &pi)) return fail(L"The game could not be started:", game);
  BOOL in_job = job && AssignProcessToJobObject(job, pi.hProcess); // (fails only in an older Windows' job of its own: then the game alone is waited for)
  ResumeThread(pi.hThread);
  CloseHandle(pi.hThread);
  if (in_job && port) {
    DWORD msg;
    ULONG_PTR key;
    LPOVERLAPPED ov;
    while (GetQueuedCompletionStatus(port, &msg, &key, &ov, INFINITE))
      if (key == (ULONG_PTR)job && msg == JOB_OBJECT_MSG_ACTIVE_PROCESS_ZERO) break;
  } else {
    WaitForSingleObject(pi.hProcess, INFINITE);
  }
  DWORD code = 0;
  GetExitCodeProcess(pi.hProcess, &code);
  return (int)code;
}
