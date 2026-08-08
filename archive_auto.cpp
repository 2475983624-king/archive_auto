// archive_auto.cpp
// Auto-rename & extract tool for Baidu Netdisk archive downloads.
//
// What it does:
//   1. Watches the Baidu Netdisk download folder (background, "watch" mode).
//   2. Any file whose name ends with exactly 2 CJK watermark characters
//      (e.g. "sample.rar游戏") is renamed to a normal archive ("sample.rar").
//   3. The archive is extracted with WinRAR using the configured password.
//   4. Every action is logged (UTF-8) so you can see which game each file was.
//
// Build (modern MinGW-w64 / WinLibs):
//   g++ -std=c++20 -O2 -static -municode archive_auto.cpp -o archive_auto.exe
//
// Usage:
//   archive_auto.exe watch          background monitor (default)
//   archive_auto.exe scan [dir]     process all matching files in dir once
//   archive_auto.exe extract <file> process a single file
//   archive_auto.exe fix            unwrap already-extracted junk into 已解压的解压
//   archive_auto.exe help           show usage

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>

#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

using std::wstring;

// ---------------------------------------------------------------------------
// Config
// ---------------------------------------------------------------------------

struct Config {
    wstring downloadDir;          // Baidu Netdisk download folder to watch
    wstring outputDir;            // where archives are extracted to
    wstring winRarPath;           // path to WinRAR.exe
    wstring password;             // archive password (empty = none)
    bool    overwrite = true;     // overwrite existing files on extract
    bool    deleteAfterExtract = false; // delete the archive after success
    wstring logFile;              // log file path (empty = default)
};

static wstring g_exeDir;          // directory of the running exe
static wstring g_logPath;         // resolved log file path

// Final output folder: all unwrapped game content lands flat in here.
static const wchar_t kDefaultOutDirName[] = L"已解压的解压";
// Legacy one-time extraction folder from the old single-level version; "fix"
// sweeps whatever is left in it into the final output folder.
static const wchar_t kLegacyOutDirName[] = L"已解压";

// ---------------------------------------------------------------------------
// Small string / path helpers
// ---------------------------------------------------------------------------

static void trimInPlace(wstring& s) {
    const wchar_t* ws = L" \t\r\n\xFEFF";
    size_t a = s.find_first_not_of(ws);
    if (a == wstring::npos) { s.clear(); return; }
    size_t b = s.find_last_not_of(ws);
    s = s.substr(a, b - a + 1);
}

static wstring toLowerAscii(const wstring& s) {
    wstring r = s;
    for (wchar_t& c : r) if (c >= L'A' && c <= L'Z') c += 32;
    return r;
}

static wstring fileNameOf(const wstring& p) {
    size_t pos = p.find_last_of(L"\\/");
    return (pos == wstring::npos) ? p : p.substr(pos + 1);
}

static wstring dirOf(const wstring& p) {
    size_t pos = p.find_last_of(L"\\/");
    return (pos == wstring::npos) ? L"." : p.substr(0, pos);
}

static wstring stripExtension(const wstring& name) {
    size_t dot = name.find_last_of(L'.');
    return (dot == wstring::npos) ? name : name.substr(0, dot);
}

// ---------------------------------------------------------------------------
// Unicode helpers
// ---------------------------------------------------------------------------

static std::string toUtf8(const wstring& w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), NULL, 0, NULL, NULL);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, NULL, NULL);
    return s;
}

static bool readFileUtf16(const wstring& path, wstring& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size;
    GetFileSizeEx(h, &size);
    std::vector<char> bytes((size_t)size.QuadPart);
    DWORD rd = 0;
    ReadFile(h, bytes.data(), (DWORD)bytes.size(), &rd, NULL);
    CloseHandle(h);
    if (rd >= 3 && (unsigned char)bytes[0] == 0xEF &&
                   (unsigned char)bytes[1] == 0xBB &&
                   (unsigned char)bytes[2] == 0xBF) {
        bytes.erase(bytes.begin(), bytes.begin() + 3);   // strip UTF-8 BOM
    }
    int n = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), NULL, 0);
    out.assign(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), &out[0], n);
    return true;
}

static bool writeFileUtf8(const wstring& path, const wstring& content) {
    static const char bom[] = "\xEF\xBB\xBF";
    std::string body = toUtf8(content);
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, NULL,
                           CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0;
    WriteFile(h, bom, 3, &w, NULL);
    WriteFile(h, body.data(), (DWORD)body.size(), &w, NULL);
    CloseHandle(h);
    return true;
}

// ---------------------------------------------------------------------------
// Logging (console + UTF-8 file)
// ---------------------------------------------------------------------------

// Write raw UTF-8 bytes to stdout so both a real console and VS Code's
// terminal (UTF-8) display Chinese correctly.
static void consoleWrite(const wstring& s) {
    std::string utf = toUtf8(s);
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hOut != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(hOut, utf.data(), (DWORD)utf.size(), &written, NULL);
    }
}

static void logMsg(const wstring& msg) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t ts[64];
    swprintf(ts, 64, L"[%04d-%02d-%02d %02d:%02d:%02d] ",
             st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    wstring line = wstring(ts) + msg + L"\r\n";
    consoleWrite(line);
    if (g_logPath.empty()) return;
    HANDLE h = CreateFileW(g_logPath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ,
                           NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return;
    std::string utf = toUtf8(line);
    DWORD written = 0;
    WriteFile(h, utf.data(), (DWORD)utf.size(), &written, NULL);
    CloseHandle(h);
}

// ---------------------------------------------------------------------------
// Config load / save
// ---------------------------------------------------------------------------

static bool pathExists(const wstring& p) {
    return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
}

static bool isDirectory(const wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return (a != INVALID_FILE_ATTRIBUTES) && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static bool loadConfig(const wstring& path, Config& cfg) {
    wstring content;
    if (!readFileUtf16(path, content)) return false;
    std::wistringstream ss(content);
    wstring line;
    while (std::getline(ss, line)) {
        trimInPlace(line);
        if (line.empty() || line[0] == L';' || line[0] == L'#') continue;
        if (line[0] == L'[') continue;                   // ignore section headers
        size_t eq = line.find(L'=');
        if (eq == wstring::npos) eq = line.find(L':');
        if (eq == wstring::npos) continue;
        wstring key = line.substr(0, eq);
        trimInPlace(key);
        wstring val = line.substr(eq + 1);
        trimInPlace(val);
        size_t c = val.find(L';');                       // inline comment
        if (c != wstring::npos) { val = val.substr(0, c); trimInPlace(val); }
        wstring k = toLowerAscii(key);
        if      (k == L"downloaddir") cfg.downloadDir = val;
        else if (k == L"outputdir")   cfg.outputDir = val;
        else if (k == L"winrarpath")  cfg.winRarPath = val;
        else if (k == L"password")    cfg.password = val;
        else if (k == L"overwrite")   cfg.overwrite = (val != L"0" && val != L"false" && val != L"no");
        else if (k == L"deleteafterextract") cfg.deleteAfterExtract = (val != L"0" && val != L"false" && val != L"no");
        else if (k == L"logfile")     cfg.logFile = val;
    }
    if (cfg.winRarPath.empty()) cfg.winRarPath = L"C:\\Program Files\\WinRAR\\WinRAR.exe";
    if (cfg.outputDir.empty())  cfg.outputDir = cfg.downloadDir + L"\\" + kDefaultOutDirName;
    return true;
}

static void saveDefaultConfig(const wstring& path, const Config& cfg) {
    wstring content;
    content += L"; archive_auto config\r\n";
    content += L"; Baidu Netdisk download folder to watch. EDIT THIS to your real folder.\r\n";
    content += L"[Paths]\r\n";
    content += L"DownloadDir=" + cfg.downloadDir + L"\r\n";
    content += L"OutputDir=\r\n";                        // default: <DownloadDir>\已解压的解压
    content += L"WinRARPath=C:\\Program Files\\WinRAR\\WinRAR.exe\r\n";
    content += L"\r\n[Options]\r\n";
    content += L"Password=" + cfg.password + L"\r\n";
    content += L"Overwrite=1\r\n";
    content += L"DeleteArchiveAfterExtract=0\r\n";
    content += L"LogFile=archive_auto.log\r\n";
    writeFileUtf8(path, content);
}

// ---------------------------------------------------------------------------
// CJK watermark detection
// ---------------------------------------------------------------------------

static bool isCJK(wchar_t c) {
    return (c >= 0x3400 && c <= 0x4DBF) || (c >= 0x4E00 && c <= 0x9FFF);
}

// True if the filename ends with exactly 2 CJK watermark characters.
static bool hasWatermarkSuffix(const wstring& name) {
    return name.size() >= 2 &&
           isCJK(name[name.size() - 1]) &&
           isCJK(name[name.size() - 2]);
}

static wstring stripWatermarkSuffix(const wstring& name) {
    return name.substr(0, name.size() - 2);
}

// ---------------------------------------------------------------------------
// File readiness (Baidu may still be writing / finalizing the file)
// ---------------------------------------------------------------------------

static bool fileIsStable(const wstring& path) {
    LARGE_INTEGER s1 = {}, s2 = {};
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, 0, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;         // locked -> still in use
    GetFileSizeEx(h, &s1);
    CloseHandle(h);
    Sleep(1200);                                         // wait and compare again
    h = CreateFileW(path.c_str(), GENERIC_READ, 0, NULL,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    GetFileSizeEx(h, &s2);
    CloseHandle(h);
    return s1.QuadPart == s2.QuadPart;
}

static bool waitFileReady(const wstring& path, int timeoutMs = 600000) {
    for (int waited = 0; waited < timeoutMs; waited += 1500) {
        if (fileIsStable(path)) return true;
        Sleep(300);
    }
    return false;
}

// ---------------------------------------------------------------------------
// Unique path (avoid collisions after stripping the watermark)
// ---------------------------------------------------------------------------

static wstring makeUniquePath(const wstring& dir, const wstring& base) {
    wstring candidate = dir + L"\\" + base;
    if (!pathExists(candidate)) return candidate;
    size_t dot = base.find_last_of(L'.');
    wstring stem = base, ext;
    if (dot != wstring::npos) { stem = base.substr(0, dot); ext = base.substr(dot); }
    for (int i = 1; i < 1000; ++i) {
        candidate = dir + L"\\" + stem + L" (" + std::to_wstring(i) + L")" + ext;
        if (!pathExists(candidate)) return candidate;
    }
    return dir + L"\\" + base;
}

// ---------------------------------------------------------------------------
// First-level content listing (helps identify what game a package is)
// ---------------------------------------------------------------------------

static wstring listFirstLevel(const wstring& dir, int maxEntries = 30) {
    wstring pattern = dir + L"\\*";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return wstring();
    std::vector<wstring> items;
    do {
        wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        wstring entry = name;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) entry += L"\\";
        items.push_back(entry);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    wstring out;
    int shown = 0;
    for (const wstring& it : items) {
        if (shown >= maxEntries) break;
        if (!out.empty()) out += L", ";
        out += it;
        ++shown;
    }
    if (items.size() > (size_t)shown) out += L", ...";
    return out;
}

// ---------------------------------------------------------------------------
// WinRAR extraction
// ---------------------------------------------------------------------------

static bool runWinRar(const Config& cfg, const wstring& archive,
                      const wstring& destDir, wstring& errOut) {
    CreateDirectoryW(cfg.outputDir.c_str(), NULL);       // make sure parents exist
    CreateDirectoryW(destDir.c_str(), NULL);

    wstring cmd = L"\"" + cfg.winRarPath + L"\" x -ibck -o+ -y";
    if (!cfg.password.empty()) cmd += L" -p" + cfg.password;
    cmd += L" \"" + archive + L"\" \"" + destDir + L"\"";

    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(0);

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    ZeroMemory(&pi, sizeof(pi));
    si.cb = sizeof(si);

    if (!CreateProcessW(NULL, buf.data(), NULL, NULL, FALSE,
                        CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        wchar_t eb[64];
        swprintf(eb, 64, L"%lu", (unsigned long)GetLastError());
        errOut = L"CreateProcess failed (err " + wstring(eb) + L")";
        return false;
    }

    // Timeout guard: a stuck WinRAR (e.g. a prompt) should not hang us forever.
    DWORD waitMs = 60 * 60 * 1000;
    DWORD wr = WaitForSingleObject(pi.hProcess, waitMs);
    bool ok = true;
    if (wr == WAIT_TIMEOUT) {
        TerminateProcess(pi.hProcess, 1);
        errOut = L"WinRAR timed out after 60 min";
        ok = false;
    } else {
        DWORD code = 0;
        GetExitCodeProcess(pi.hProcess, &code);
        if (code != 0) {
            wchar_t eb[64];
            swprintf(eb, 64, L"%lu", (unsigned long)code);
            errOut = L"WinRAR exit code " + wstring(eb);
            ok = false;
        }
    }
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return ok;
}

// ---------------------------------------------------------------------------
// Nested-archive (套娃) unwrapping helpers
// ---------------------------------------------------------------------------

static bool hasArchiveExt(const wstring& name) {
    wstring n = toLowerAscii(name);
    size_t dot = n.find_last_of(L'.');
    if (dot == wstring::npos || dot == n.size() - 1) return false;
    wstring ext = n.substr(dot + 1);
    return ext == L"rar" || ext == L"zip" || ext == L"7z" || ext == L"iso" ||
           ext == L"tar" || ext == L"gz" || ext == L"tgz" || ext == L"bz2" ||
           ext == L"xz" || ext == L"cab";
}

// Collect every archive file anywhere under dir (recursive).
static void collectAllArchives(const wstring& dir, std::vector<wstring>& out) {
    wstring pattern = dir + L"\\*";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        wstring full = dir + L"\\" + name;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            collectAllArchives(full, out);
        } else if (hasArchiveExt(name)) {
            out.push_back(full);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

// Move a single file/dir into dstDir, uniquifying the name on collision.
static void moveItemTo(const wstring& src, const wstring& dstDir) {
    wstring name = fileNameOf(src);
    wstring target = makeUniquePath(dstDir, name);
    SetFileAttributesW(src.c_str(), FILE_ATTRIBUTE_NORMAL);
    if (MoveFileExW(src.c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH)) return;
    wchar_t eb[64];
    swprintf(eb, 64, L"%lu", (unsigned long)GetLastError());
    logMsg(L"move failed (" + wstring(eb) + L"): " + src + L" -> " + target);
}

// Move every top-level item of srcDir into dstDir (flat, no origin folder).
static void moveContentsUp(const wstring& dstDir, const wstring& srcDir) {
    wstring pattern = srcDir + L"\\*";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        wstring name = fd.cFileName;
        if (name == L"." || name == L"..") continue;
        moveItemTo(srcDir + L"\\" + name, dstDir);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

// Recursively delete a file or a whole directory tree.
static void removeTree(const wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES) return;
    if (!(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
        DeleteFileW(path.c_str());
        return;
    }
    wstring pattern = path + L"\\*";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            wstring name = fd.cFileName;
            if (name == L"." || name == L"..") continue;
            removeTree(path + L"\\" + name);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);
    RemoveDirectoryW(path.c_str());
}

static const int kMaxNestDepth = 10;

// Extract `archive` into finalDir, then keep unwrapping any nested archives
// until only real content remains. All final content lands flat inside
// finalDir (no per-origin subfolders). The input archive is DELETED on success
// and left untouched on failure (callers decide what to do with it).
static bool unwrapArchiveTree(const Config& cfg, const wstring& archive,
                              const wstring& finalDir, const wstring& label) {
    CreateDirectoryW(finalDir.c_str(), NULL);
    wstring work = makeUniquePath(finalDir, L"_tmp_" + label);
    if (CreateDirectoryW(work.c_str(), NULL) == 0 && GetLastError() != ERROR_ALREADY_EXISTS) {
        logMsg(L"cannot create work dir: " + work);
        return false;
    }
    wstring err;
    if (!runWinRar(cfg, archive, work, err)) {
        removeTree(work);
        logMsg(L"EXTRACT FAILED: " + archive + L" : " + err);
        return false;
    }

    for (int depth = 0; depth < kMaxNestDepth; ++depth) {
        std::vector<wstring> archives;
        collectAllArchives(work, archives);
        if (archives.empty()) break;
        for (const wstring& a : archives) {
            wstring aName = fileNameOf(a);
            wstring tmp = makeUniquePath(dirOf(a), L"_un_" + aName);
            CreateDirectoryW(tmp.c_str(), NULL);
            wstring e2;
            if (runWinRar(cfg, a, tmp, e2)) {
                moveContentsUp(dirOf(a), tmp);
                removeTree(tmp);
                DeleteFileW(a.c_str());
                logMsg(L"  unwrapped nested: " + aName);
            } else {
                removeTree(tmp);
                logMsg(L"  nested extract FAILED (" + e2 + L"): " + aName);
                wstring failDir = finalDir + L"\\_提取失败";
                CreateDirectoryW(failDir.c_str(), NULL);
                MoveFileExW(a.c_str(), makeUniquePath(failDir, aName).c_str(), MOVEFILE_WRITE_THROUGH);
            }
        }
    }

    wstring inner = listFirstLevel(work);
    moveContentsUp(finalDir, work);
    removeTree(work);
    DeleteFileW(archive.c_str());
    logMsg(L"  final content: " + (inner.empty() ? wstring(L"(empty)") : inner));
    return true;
}

// ---------------------------------------------------------------------------
// Process one file: rename -> recursive unwrap -> delete original -> log
// ---------------------------------------------------------------------------

static void processFile(const Config& cfg, const wstring& fullPath) {
    wstring name = fileNameOf(fullPath);
    if (!hasWatermarkSuffix(name)) {
        logMsg(L"skip (no 2-CJK watermark): " + name);
        return;
    }
    logMsg(L"found: " + name);

    if (!waitFileReady(fullPath)) {
        logMsg(L"FAILED: file still locked after waiting: " + name);
        return;
    }

    wstring newName = stripWatermarkSuffix(name);
    wstring newPath = makeUniquePath(dirOf(fullPath), newName);
    if (!MoveFileExW(fullPath.c_str(), newPath.c_str(), MOVEFILE_WRITE_THROUGH)) {
        wchar_t eb[64];
        swprintf(eb, 64, L"%lu", (unsigned long)GetLastError());
        logMsg(L"RENAME FAILED (" + wstring(eb) + L"): " + name + L" -> " + newName);
        return;
    }
    logMsg(L"renamed: " + name + L" -> " + newName);

    if (unwrapArchiveTree(cfg, newPath, cfg.outputDir, newName)) {
        logMsg(L"EXTRACTED OK: " + newName + L" -> " + cfg.outputDir);
        logMsg(L"deleted original: " + newName);
    } else {
        logMsg(L"EXTRACT FAILED: " + newName + L" (original kept)");
    }
}

// ---------------------------------------------------------------------------
// "fix" mode: clean up the per-archive junk folders that previous runs of the
// old (single-level) code produced under outputDir. Unwraps the nested
// wrappers inside them and drops the real game content flat into a new
// "<downloadDir>\已解压的解压" folder, then removes the junk folders and the
// still-lying-around originals in the download dir.
// ---------------------------------------------------------------------------

// If the download dir still holds the matching original archive (same file
// name), delete it too — the user wants only the final game content left.
static void tryDeleteOriginal(const Config& cfg, const wstring& name) {
    if (name.empty()) return;
    wstring orig = cfg.downloadDir + L"\\" + name;
    if (isDirectory(orig)) return;
    if (pathExists(orig)) {
        if (DeleteFileW(orig.c_str())) logMsg(L"deleted original: " + name);
        else logMsg(L"note: could not delete original: " + orig);
    }
}

static void fixNested(const Config& cfg) {
    // The legacy "<downloadDir>\已解压" folder holds everything the old version
    // produced. Sweep it: unwrap any junk folders, and move already-final files
    // straight into the configured output folder (default 已解压的解压).
    wstring legacyDir = cfg.downloadDir + L"\\" + kLegacyOutDirName;
    wstring targetOut = cfg.outputDir;
    if (!isDirectory(legacyDir)) {
        logMsg(L"nothing to clean: " + legacyDir + L" not found");
        return;
    }
    wstring l = toLowerAscii(legacyDir), t = toLowerAscii(targetOut);
    if (l == t) {
        logMsg(L"note: legacy folder equals the output folder, nothing to consolidate");
        return;
    }
    CreateDirectoryW(targetOut.c_str(), NULL);
    logMsg(L"fix: consolidating " + legacyDir + L" -> " + targetOut);

    wstring pattern = legacyDir + L"\\*";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            wstring name = fd.cFileName;
            if (name == L"." || name == L"..") continue;
            wstring full = legacyDir + L"\\" + name;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                std::vector<wstring> probe;
                collectAllArchives(full, probe);
                if (probe.empty()) {
                    // Already-unwrapped game folder: move it whole to the final output.
                    moveItemTo(full, targetOut);
                    logMsg(L"moved game folder: " + name);
                    continue;
                }
                // Junk folder (e.g. kr (1)): unwrap archives, move loose files, delete folder.
                wstring subPattern = full + L"\\*";
                WIN32_FIND_DATAW fd2;
                HANDLE h2 = FindFirstFileW(subPattern.c_str(), &fd2);
                if (h2 != INVALID_HANDLE_VALUE) {
                    do {
                        wstring n2 = fd2.cFileName;
                        if (n2 == L"." || n2 == L"..") continue;
                        wstring f2 = full + L"\\" + n2;
                        if (fd2.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                            moveItemTo(f2, targetOut);
                        } else if (hasArchiveExt(n2)) {
                            if (unwrapArchiveTree(cfg, f2, targetOut, n2)) {
                                tryDeleteOriginal(cfg, n2);
                            } else {
                                wstring failDir = targetOut + L"\\_提取失败";
                                CreateDirectoryW(failDir.c_str(), NULL);
                                MoveFileExW(f2.c_str(), makeUniquePath(failDir, n2).c_str(), MOVEFILE_WRITE_THROUGH);
                                logMsg(L"  kept failed archive: " + n2);
                            }
                        } else {
                            moveItemTo(f2, targetOut);
                        }
                    } while (FindNextFileW(h2, &fd2));
                    FindClose(h2);
                }
                removeTree(full);
                logMsg(L"cleaned junk folder: " + name);
            } else if (hasArchiveExt(name)) {
                if (unwrapArchiveTree(cfg, full, targetOut, name)) {
                    tryDeleteOriginal(cfg, name);
                }
            } else {
                // Loose final game file: consolidate it into the output folder.
                moveItemTo(full, targetOut);
                logMsg(L"moved file: " + name);
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }

    if (isDirectory(legacyDir) && RemoveDirectoryW(legacyDir.c_str())) {
        logMsg(wstring(L"removed empty legacy folder: ") + kLegacyOutDirName);
    }

    wstring contents = listFirstLevel(targetOut);
    logMsg(L"fix done. final output: " + targetOut +
           (contents.empty() ? wstring() : (L"  [first level: " + contents + L"]")));
}

// ---------------------------------------------------------------------------
// One-shot scan of a directory
// ---------------------------------------------------------------------------

static void scanDir(const Config& cfg, const wstring& dir) {
    if (!isDirectory(dir)) {
        logMsg(L"directory not found: " + dir);
        return;
    }
    wstring pattern = dir + L"\\*";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (!hasWatermarkSuffix(fd.cFileName)) continue;
        processFile(cfg, dir + L"\\" + fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

// ---------------------------------------------------------------------------
// Background watch loop
// ---------------------------------------------------------------------------

static void watchLoop(const Config& cfg) {
    if (!isDirectory(cfg.downloadDir)) {
        logMsg(L"DownloadDir does not exist: " + cfg.downloadDir);
        logMsg(L"Open config.ini and set DownloadDir to your Baidu download folder.");
        return;
    }
    scanDir(cfg, cfg.downloadDir);                       // catch files already there

    HANDLE hDir = CreateFileW(cfg.downloadDir.c_str(), FILE_LIST_DIRECTORY,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (hDir == INVALID_HANDLE_VALUE) {
        logMsg(L"cannot open watch handle for: " + cfg.downloadDir);
        return;
    }
    logMsg(L"watching: " + cfg.downloadDir);
    logMsg(L"output:   " + cfg.outputDir);
    logMsg(L"press Ctrl+C to stop.");

    DWORD lastScan = GetTickCount();
    while (true) {
        BYTE buffer[65536];
        DWORD bytesReturned = 0;
        BOOL ok = ReadDirectoryChangesW(
            hDir, buffer, sizeof(buffer), FALSE,
            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_SIZE |
            FILE_NOTIFY_CHANGE_LAST_WRITE,
            &bytesReturned, NULL, NULL);
        if (!ok) {
            DWORD err = GetLastError();
            if (err == ERROR_NOTIFY_ENUM_DIR) {          // buffer overflow
                logMsg(L"event overflow, rescanning...");
                scanDir(cfg, cfg.downloadDir);
                continue;
            }
            logMsg(L"watch error " + std::to_wstring(err) + L", stopping.");
            break;
        }
        BYTE* p = buffer;
        while (bytesReturned >= sizeof(FILE_NOTIFY_INFORMATION) &&
               p < buffer + bytesReturned) {
            FILE_NOTIFY_INFORMATION* fni = (FILE_NOTIFY_INFORMATION*)p;
            if (fni->Action == FILE_ACTION_ADDED ||
                fni->Action == FILE_ACTION_RENAMED_NEW_NAME) {
                wstring name(fni->FileName, fni->FileNameLength / sizeof(wchar_t));
                if (hasWatermarkSuffix(name)) {
                    processFile(cfg, cfg.downloadDir + L"\\" + name);
                }
            }
            if (fni->NextEntryOffset == 0) break;
            p += fni->NextEntryOffset;
        }
        // Periodic fallback rescan in case events were missed.
        if (GetTickCount() - lastScan >= 30000) {
            scanDir(cfg, cfg.downloadDir);
            lastScan = GetTickCount();
        }
    }
    CloseHandle(hDir);
}

// ---------------------------------------------------------------------------
// Usage / main
// ---------------------------------------------------------------------------

static void printUsage() {
    consoleWrite(L"archive_auto - auto rename + extract Baidu Netdisk archives\n\n");
    consoleWrite(L"Usage:\n");
    consoleWrite(L"  archive_auto.exe watch            background monitor (default)\n");
    consoleWrite(L"  archive_auto.exe scan [dir]       process all matching files in dir once\n");
    consoleWrite(L"  archive_auto.exe extract <file>   process a single file\n");
    consoleWrite(L"  archive_auto.exe fix              unwrap old extracted junk into 已解压的解压\n");
    consoleWrite(L"  archive_auto.exe help             this help\n\n");
    consoleWrite(L"Config is read from config.ini next to the exe.\n");
}

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);

    wchar_t exePath[MAX_PATH];
    GetModuleFileNameW(NULL, exePath, MAX_PATH);
    wstring p(exePath);
    size_t slash = p.find_last_of(L'\\');
    g_exeDir = (slash == wstring::npos) ? L"." : p.substr(0, slash);

    Config cfg;
    cfg.downloadDir = L"C:\\Users\\Administrator\\BaiduNetdiskDownload"; // default placeholder
    cfg.password = L"";                                    // read from config.ini
    wstring cfgPath = g_exeDir + L"\\config.ini";
    if (!loadConfig(cfgPath, cfg)) {
        saveDefaultConfig(cfgPath, cfg);
    }
    if (cfg.outputDir.empty()) cfg.outputDir = cfg.downloadDir + L"\\" + kDefaultOutDirName;
    if (cfg.logFile.empty()) cfg.logFile = L"archive_auto.log";
    if (cfg.logFile.find(L'\\') == wstring::npos && cfg.logFile.find(L'/') == wstring::npos) {
        cfg.logFile = g_exeDir + L"\\" + cfg.logFile;   // resolve relative log path
    }
    g_logPath = cfg.logFile;

    wstring mode = (argc > 1) ? argv[1] : L"watch";
    if (mode == L"help" || mode == L"-h" || mode == L"--help") { printUsage(); return 0; }

    if (mode == L"scan") {
        wstring dir = cfg.downloadDir;
        if (argc > 2) dir = argv[2];
        logMsg(L"scan: " + dir);
        scanDir(cfg, dir);
        return 0;
    }
    if (mode == L"extract") {
        if (argc < 3) { printUsage(); return 1; }
        processFile(cfg, argv[2]);
        return 0;
    }
    if (mode == L"fix") {
        fixNested(cfg);
        return 0;
    }
    if (mode != L"watch") {
        consoleWrite(L"unknown command: " + mode + L"\n");
        printUsage();
        return 1;
    }
    watchLoop(cfg);
    return 0;
}
