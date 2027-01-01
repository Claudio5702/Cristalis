// First launch without game data: this program holds no part of the game's
// pictures, sounds or text. The player points it at the files of their own copy
// of Crystal Defenders (Xbox 360), which are copied into the "game" folder next
// to the program, or into the data folder given with --data.
#include "setup.h"
#include "guest.h"
#include "translations.h"

#include <windows.h>

#include <shlobj.h>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/file.h>
#endif

#include <file.h>
#include <image.h>
#include <xex.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

static const wchar_t* Text(const wchar_t* french, const wchar_t* english)
{
    return Translate(french, english);
}

// The folder must hold the game's executable and its data.
static bool LooksLikeTheGame(const std::filesystem::path& folder)
{
    char magic[4]{};
    if (FILE* file = _wfopen((folder / "default.xex").c_str(), L"rb"))
    {
        fread(magic, 1, 4, file);
        fclose(file);
    }
    std::error_code error;
    return memcmp(magic, "XEX2", 4) == 0 && std::filesystem::exists(folder / "Media" / "sound.bin", error);
}

// ---- Xbox 360 content package (STFS) ----
// The game as it sits on the console's storage: one file named by a long
// hexadecimal number, in <title id>\000D0000\. It is a small file system: 4 KB
// blocks, with a block of hashes inserted before every 170 data blocks and
// further ones at each higher level.

constexpr uint32_t kTitleId = 0x58410989; // Crystal Defenders

static uint32_t Big32(const uint8_t* p)
{
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
}

static uint32_t Little24(const uint8_t* p)
{
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16);
}

struct Package
{
    FILE* file{};
    uint32_t firstHashTable{}; // file offset of the first hash block
    uint32_t tableShift{};     // 0: one hash block at each position, 1: two

    uint64_t BlockOffset(uint32_t block) const
    {
        uint32_t backing = (((block + 0xAA) / 0xAA) << tableShift) + block;
        if (block >= 0xAA)
        {
            backing += ((block + 0x70E4) / 0x70E4) << tableShift;
            if (block >= 0x70E4)
                backing += 1u << tableShift;
        }
        return (uint64_t(backing) << 12) + firstHashTable;
    }

    bool ReadBlock(uint32_t block, uint8_t* out) const
    {
        return _fseeki64(file, int64_t(BlockOffset(block)), SEEK_SET) == 0 && fread(out, 1, 0x1000, file) == 0x1000;
    }

    // The block following one in a chain, from its entry in the hash block.
    // Only for packages with single hash blocks, where there is no choice of
    // table to make.
    bool NextBlock(uint32_t block, uint32_t& next) const
    {
        if (tableShift != 0)
            return false;
        uint32_t table = block < 0xAA ? 0 : (block / 0xAA) * 0xAB + (block / 0x70E4) + 1 + (block >= 0x70E4 ? 1 : 0);
        uint8_t entry[0x18];
        uint64_t offset = (uint64_t(table) << 12) + firstHashTable + (block % 0xAA) * 0x18;
        if (_fseeki64(file, int64_t(offset), SEEK_SET) != 0 || fread(entry, 1, sizeof(entry), file) != sizeof(entry))
            return false;
        next = (uint32_t(entry[0x15]) << 16) | (uint32_t(entry[0x16]) << 8) | entry[0x17];
        return true;
    }
};

// Is this file a package of the game?
static bool IsGamePackage(const std::filesystem::path& path)
{
    uint8_t header[0x364]{};
    bool ok = false;
    if (FILE* file = _wfopen(path.c_str(), L"rb"))
    {
        ok = fread(header, 1, sizeof(header), file) == sizeof(header);
        fclose(file);
    }
    return ok && (memcmp(header, "LIVE", 4) == 0 || memcmp(header, "PIRS", 4) == 0 || memcmp(header, "CON ", 4) == 0) &&
        Big32(header + 0x360) == kTitleId;
}

// Looks for the package in a folder and the few levels below it: the player may
// point at the game's folder, the title id folder, or the one holding the file.
static std::filesystem::path FindPackage(const std::filesystem::path& folder)
{
    std::error_code error;
    for (auto it = std::filesystem::recursive_directory_iterator(folder, std::filesystem::directory_options::skip_permission_denied, error);
         !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error))
    {
        if (it.depth() > 3)
        {
            it.disable_recursion_pending();
            continue;
        }
        std::error_code ignored;
        if (it->is_regular_file(ignored) && it->file_size(ignored) > 0x10000 && IsGamePackage(it->path()))
            return it->path();
    }
    return {};
}

// How far --prepare's copying is, by the bytes written: a "progress" line for each hundredth, 0.10 to 0.90.
struct CopyProgress
{
    const char* text{};
    uint64_t total{}, done{};
    int shown = 10;

    void Add(uint64_t bytes)
    {
        done += bytes;
        const int now = 10 + (done < total ? int(double(done) / double(total) * 80) : 80);
        if (now == shown)
            return;
        shown = now;
        printf("progress 0.%d %s\n", now, text);
        fflush(stdout);
    }
};

// Writes every file of the package under the target folder; onlyProgram: all but default.xex are left empty.
static bool ExtractPackage(const std::filesystem::path& path, const std::filesystem::path& target, bool onlyProgram = false,
    CopyProgress* progress = nullptr)
{
    Package package;
    package.file = _wfopen(path.c_str(), L"rb");
    if (package.file == nullptr)
        return false;

    uint8_t header[0x400]{};
    bool ok = fread(header, 1, sizeof(header), package.file) == sizeof(header);
    package.firstHashTable = (Big32(header + 0x340) + 0xFFF) & 0xFFFFF000;
    package.tableShift = (header[0x37B] & 1) ? 0 : 1;
    uint32_t tableBlocks = uint32_t(header[0x37C]) | (uint32_t(header[0x37D]) << 8);
    uint32_t tableBlock = Little24(header + 0x37E);

    struct Entry
    {
        std::string name;
        bool directory;
        bool consecutive;
        uint32_t blocks, firstBlock, parent, size;
    };
    std::vector<Entry> entries;
    std::vector<uint8_t> block(0x1000);
    for (uint32_t i = 0; ok && i < tableBlocks; i++)
    {
        ok = package.ReadBlock(tableBlock, block.data());
        for (uint32_t e = 0; ok && e < 0x40; e++)
        {
            const uint8_t* raw = block.data() + e * 0x40;
            uint32_t length = raw[0x28] & 0x3F;
            Entry entry;
            entry.name.assign((const char*)raw, length);
            entry.directory = raw[0x28] & 0x80;
            entry.consecutive = raw[0x28] & 0x40;
            entry.blocks = Little24(raw + 0x29);
            entry.firstBlock = Little24(raw + 0x2F);
            entry.parent = (uint32_t(raw[0x32]) << 8) | raw[0x33];
            entry.size = Big32(raw + 0x34);
            entries.push_back(entry); // unused slots are kept: parents are slot numbers
        }
        if (ok && i + 1 < tableBlocks)
            ok = package.NextBlock(tableBlock, tableBlock) || (tableBlock++, package.tableShift != 0);
    }

    for (const Entry& entry : entries)
    {
        if (progress != nullptr && !entry.name.empty() && !entry.directory)
            progress->total += entry.size;
    }

    for (size_t i = 0; ok && i < entries.size(); i++)
    {
        const Entry& entry = entries[i];
        if (entry.name.empty())
            continue;
        std::filesystem::path relative = entry.name;
        for (uint32_t parent = entry.parent, depth = 0; parent != 0xFFFF && parent < entries.size() && depth < 16; depth++)
        {
            relative = std::filesystem::path(entries[parent].name) / relative;
            parent = entries[parent].parent;
        }
        // Names come from the package: nothing may land outside the target.
        if (relative.is_absolute() || relative.generic_string().find("..") != std::string::npos)
            continue;

        std::error_code error;
        std::filesystem::path out = target / relative;
        if (entry.directory)
        {
            std::filesystem::create_directories(out, error);
            continue;
        }
        std::filesystem::create_directories(out.parent_path(), error);
        FILE* file = _wfopen(out.c_str(), L"wb");
        ok = file != nullptr;
        uint32_t current = entry.firstBlock;
        for (uint32_t remaining = onlyProgram && entry.name != "default.xex" ? 0 : entry.size; ok && remaining != 0;)
        {
            uint32_t chunk = remaining < 0x1000 ? remaining : 0x1000;
            ok = package.ReadBlock(current, block.data()) && fwrite(block.data(), 1, chunk, file) == chunk;
            remaining -= chunk;
            if (ok && progress != nullptr)
                progress->Add(chunk);
            if (ok && remaining != 0)
            {
                if (entry.consecutive)
                    current++;
                else
                    ok = package.NextBlock(current, current);
            }
        }
        if (file != nullptr)
            fclose(file);
    }
    fclose(package.file);
    return ok;
}

#ifdef _WIN32
static std::filesystem::path BrowseForFolder()
{
    BROWSEINFOW info{};
    info.lpszTitle = Text(L"Choisissez le dossier de votre copie de Crystal Defenders (Xbox 360) : le dossier « CRYSTAL DEFENDERS » ou « 58410989 » copié depuis la console, ou un dossier contenant default.xex.",
        L"Choose the folder of your copy of Crystal Defenders (Xbox 360): the \"CRYSTAL DEFENDERS\" or \"58410989\" folder copied from the console, or a folder holding default.xex.");
    info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_NONEWFOLDERBUTTON;
    PIDLIST_ABSOLUTE item = SHBrowseForFolderW(&info);
    if (item == nullptr)
        return {};
    wchar_t path[MAX_PATH]{};
    SHGetPathFromIDListW(item, path);
    CoTaskMemFree(item);
    return path;
}

#endif

bool RunFirstTimeSetup(const std::filesystem::path& programFolder, const std::filesystem::path& gameFolder)
{
    // The console's folder dropped next to the program is installed without a
    // question: the simplest way on a Steam Deck, where dialogs are awkward.
    {
        std::filesystem::path package = FindPackage(programFolder);
        std::filesystem::path target = gameFolder / "game";
        if (!package.empty())
        {
            std::error_code error;
            std::filesystem::create_directories(target, error);
            if (ExtractPackage(package, target) && LooksLikeTheGame(target))
                return true;
        }
    }

#ifndef _WIN32
    // No folder dialog here: the game is installed from a folder dropped next
    // to the program, which is what was just looked for.
    MessageBoxW(nullptr, Text(L"Le jeu n'est pas install\u00e9.\n\nCopiez le dossier CRYSTAL DEFENDERS (ou 58410989) de votre console \u00e0 c\u00f4t\u00e9 de ce programme, puis relancez-le.",
        L"The game is not installed.\n\nCopy your console's CRYSTAL DEFENDERS (or 58410989) folder next to this program, then start it again."),
        L"Crystal Defenders", MB_OK | MB_ICONINFORMATION);
    return false;
#else
    // CD_SETUP_SOURCE=<folder>: take the game from there without asking (tests).
    const wchar_t* preset = _wgetenv(L"CD_SETUP_SOURCE");
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const wchar_t* title = Text(L"Crystal Defenders - installation", L"Crystal Defenders - setup");

    if (preset == nullptr && MessageBoxW(nullptr,
            Text(L"Bienvenue !\n\n"
                 L"Ce programme fait tourner Crystal Defenders (Xbox 360) sur PC, mais il ne contient pas les données du jeu. "
                 L"Il faut votre propre copie du jeu : le dossier « CRYSTAL DEFENDERS » (ou « 58410989 ») tel qu'il se trouve sur le "
                 L"stockage de la console.\n\n"
                 L"Cliquez sur OK pour indiquer ce dossier. Le jeu sera installé à côté du programme, une seule fois.",
                L"Welcome!\n\n"
                L"This program runs Crystal Defenders (Xbox 360) on PC, but it does not contain the game's data. "
                L"It needs your own copy of the game: the \"CRYSTAL DEFENDERS\" (or \"58410989\") folder as found on the console's "
                L"storage.\n\n"
                L"Click OK to choose that folder. The game will be installed next to the program, once."),
            title, MB_OKCANCEL | MB_ICONINFORMATION) != IDOK)
        return false;

    for (;;)
    {
        std::filesystem::path source = preset != nullptr ? std::filesystem::path(preset) : BrowseForFolder();
        if (source.empty())
            return false;
        // Either the console's package, or files someone already extracted.
        std::filesystem::path package = LooksLikeTheGame(source) ? std::filesystem::path() : FindPackage(source);
        if (!LooksLikeTheGame(source) && package.empty())
        {
            if (preset != nullptr)
                return false;
            if (MessageBoxW(nullptr,
                    Text(L"Le jeu n'a pas été trouvé dans ce dossier. Il faut le dossier « CRYSTAL DEFENDERS » ou « 58410989 » de la console, ou un dossier contenant default.xex et Media.\n\nChoisir un autre dossier ?",
                        L"The game was not found in this folder. It takes the console's \"CRYSTAL DEFENDERS\" or \"58410989\" folder, or a folder holding default.xex and Media.\n\nChoose another folder?"),
                    title, MB_RETRYCANCEL | MB_ICONWARNING) != IDRETRY)
                return false;
            continue;
        }

        std::error_code error;
        std::filesystem::path target = gameFolder / "game";
        std::filesystem::create_directories(target, error);
        if (!package.empty())
        {
            HCURSOR previous = SetCursor(LoadCursorW(nullptr, (LPCWSTR)IDC_WAIT));
            if (!ExtractPackage(package, target))
                error = std::make_error_code(std::errc::io_error);
            SetCursor(previous);
        }
        else
        {
            std::filesystem::copy(source, target, std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing, error);
        }
        if (error || !LooksLikeTheGame(target))
        {
            std::wstring message = Text(L"La copie des fichiers a échoué. Vérifiez qu'il reste de la place et que le dossier du programme est accessible en écriture.\n\n",
                L"Copying the files failed. Check there is free space and that the program's folder can be written to.\n\n");
            message += std::filesystem::path(error.message()).wstring();
            MessageBoxW(nullptr, message.c_str(), title, MB_OK | MB_ICONERROR);
            return false;
        }
        return true;
    }
#endif
}

// ---- --prepare (RecompLauncher's setup step) ----
// It prints "progress <0 to 1> <text>", and "wrong-input game <why>" for a copy that is not the right one.

static const char kWrongCopy[] = "wrong-input game This copy is damaged, or not from the version of the game this program was made for.";

static void Say(const char* line)
{
    printf("%s\n", line);
    fflush(stdout);
}

// Is this folder's default.xex whole, and the one this program was made from? The same check as main()'s
// at each start, for a file that may also be damaged.
static bool HoldsTheRightGame(const std::filesystem::path& folder)
{
    if (!LooksLikeTheGame(folder))
        return false;
    std::vector<uint8_t> file = LoadFile(folder / "default.xex");
    const size_t size = file.size();
    if (size < sizeof(Xex2Header))
        return false;
    const auto* header = reinterpret_cast<const Xex2Header*>(file.data());
    const uint64_t headerSize = header->headerSize, security = header->securityOffset;
    if (headerSize > size || security + sizeof(Xex2SecurityInfo) > headerSize ||
        reinterpret_cast<const Xex2SecurityInfo*>(file.data() + security)->imageSize != PPC_IMAGE_SIZE)
        return false;
    // XenonUtils reads as far as the header says: in a file cut short, that is these zeros, which its
    // hashes then refuse.
    file.resize(size + PPC_IMAGE_SIZE + 0x10000);
    Image image = Image::ParseImage(file.data(), file.size());
    return image.data != nullptr && image.base == PPC_IMAGE_BASE && image.size == PPC_IMAGE_SIZE;
}

// Held until the program ends, however it ends: one --prepare at a time for a folder.
static bool LockFolder(const std::filesystem::path& folder)
{
#ifdef _WIN32
    return CreateFileW((folder / "prepare.lock").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_DELETE_ON_CLOSE, nullptr) != INVALID_HANDLE_VALUE;
#else
    int file = open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    return file >= 0 && flock(file, LOCK_EX | LOCK_NB) == 0;
#endif
}

// Copies what a folder holds, as std::filesystem::copy does, and says how far it is.
static bool CopyFolder(const std::filesystem::path& from, const std::filesystem::path& to, CopyProgress& progress)
{
    namespace fs = std::filesystem;
    std::error_code error;
    std::vector<fs::path> files;
    fs::create_directories(to, error);
    for (auto it = fs::recursive_directory_iterator(from, fs::directory_options::follow_directory_symlink, error);
         !error && it != fs::recursive_directory_iterator(); it.increment(error))
    {
        const fs::path relative = it->path().lexically_relative(from);
        if (it->is_directory(error))
            fs::create_directories(to / relative, error);
        else if (!error)
        {
            files.push_back(relative);
            progress.total += it->file_size(error);
        }
        if (error)
            return false;
    }

    bool ok = !error;
    std::vector<uint8_t> block(0x100000);
    for (size_t i = 0; ok && i < files.size(); i++)
    {
        // Opened by their own names: _wfopen takes any letter case on Linux, where two files may differ by it only
        std::ifstream in(from / files[i], std::ios::binary);
        std::ofstream out(to / files[i], std::ios::binary);
        ok = in && out;
        while (ok && in)
        {
            in.read(reinterpret_cast<char*>(block.data()), std::streamsize(block.size()));
            out.write(reinterpret_cast<const char*>(block.data()), in.gcount());
            ok = bool(out);
            progress.Add(uint64_t(in.gcount()));
        }
        out.close();
        ok = ok && out;
    }
    return ok && progress.done == progress.total;
}

// The copy the game was installed from, or the last good one chosen since, is noted beside the game.
// RecompLauncher gives it again after each release: by then the folder may still be there without the
// game in it, which is no reason to refuse it. A game installed before there was a note gets one at the next run,
// with that copy unchecked (empty without one): what is installed keeps starting.
static bool IsNotedCopy(const std::filesystem::path& note, const std::filesystem::path& source)
{
    const std::vector<uint8_t> noted = LoadFile(note);
    const auto& path = source.native();
    return noted.size() == path.size() * sizeof(path[0]) && memcmp(noted.data(), path.data(), noted.size()) == 0;
}

static void NoteCopy(const std::filesystem::path& note, const std::filesystem::path& source)
{
    if (FILE* file = _wfopen(note.c_str(), L"wb"))
    {
        fwrite(source.c_str(), sizeof(source.native()[0]), source.native().size(), file);
        fclose(file);
    }
}

int PrepareGame(const std::filesystem::path& source, const std::filesystem::path& gameFolder)
{
    namespace fs = std::filesystem;
    const fs::path game = gameFolder / "game", made = gameFolder / "game.new", old = gameFolder / "game.old", note = gameFolder / "game.from";
    std::error_code error, ignored;
    fs::create_directories(gameFolder, error);
    if (error || !LockFolder(gameFolder))
    {
        Say(error ? "The game's folder cannot be written to." : "The game is already being installed. Wait for that to finish, then try again.");
        return 1;
    }
    Say("progress 0.01 Checking the game");
    fs::remove_all(made, ignored); // what a run stopped half-way left
    const bool installed = HoldsTheRightGame(game);
    if (installed)
        fs::remove_all(old, ignored);
    const bool given = !source.empty() && fs::exists(source, ignored), noted = fs::exists(note, ignored);
    // Another copy than the noted one was just chosen: it is looked at below, even with the game installed
    if (installed && (!given || !noted || IsNotedCopy(note, source)))
    {
        if (!noted)
            NoteCopy(note, given ? source : fs::path());
        Say("progress 1 Already installed");
        return 0;
    }
    if (source.empty())
    {
        Say("The installed game is missing or damaged. Choose your copy of Crystal Defenders to install it again.");
        return 1;
    }

    // The package itself, the console's folder, or files already extracted (their folder or default.xex)
    fs::path package, folder = source;
    if (fs::is_regular_file(source, ignored))
    {
        folder = source.parent_path();
        if (source.filename() != "default.xex")
            package = source;
    }
    else if (!LooksLikeTheGame(source))
    {
        package = FindPackage(source);
    }
    if (package.empty() ? !LooksLikeTheGame(folder) : !IsGamePackage(package))
    {
        Say("wrong-input game This is not Crystal Defenders for Xbox 360. Choose the console's CRYSTAL DEFENDERS (or 58410989) folder, "
            "the file in it, or a folder with default.xex and Media.");
        return 1;
    }

    if (package.empty())
    {
        if (!HoldsTheRightGame(folder))
        {
            Say("wrong-input game The default.xex in this folder is damaged, or not from the version of the game this program was made for.");
            return 1;
        }
        const fs::path inside = fs::weakly_canonical(gameFolder, ignored).lexically_relative(fs::weakly_canonical(folder, ignored));
        if (!inside.empty() && *inside.begin() != "..")
        {
            Say("wrong-input game The game would be installed inside this folder. Move your copy to a folder of its own, then choose it there.");
            return 1;
        }
    }
    if (installed)
    {
        // Of a package, only the default.xex is taken out to look at it
        const bool right = package.empty() || (ExtractPackage(package, made, true) && HoldsTheRightGame(made));
        fs::remove_all(made, ignored);
        if (!right)
        {
            Say(kWrongCopy);
            return 1;
        }
        NoteCopy(note, source);
        Say("progress 1 Already installed");
        return 0;
    }

    // Beside the old one, which is replaced once the new one is whole
    if (package.empty())
    {
        Say("progress 0.1 Copying the game");
        CopyProgress progress{ "Copying the game" };
        if (!CopyFolder(folder, made, progress))
            error = std::make_error_code(std::errc::io_error);
    }
    else
    {
        Say("progress 0.1 Unpacking the game");
        fs::create_directories(made, error);
        CopyProgress progress{ "Unpacking the game" };
        if (!error && !ExtractPackage(package, made, false, &progress))
            error = std::make_error_code(std::errc::io_error);
    }
    if (error)
    {
        fs::remove_all(made, ignored);
        Say("The game could not be installed. Check that there is free space, and that your copy is whole.");
        return 1;
    }
    Say("progress 0.9 Checking the installed game");
    if (!HoldsTheRightGame(made))
    {
        fs::remove_all(made, ignored);
        Say(kWrongCopy);
        return 1;
    }
    fs::remove_all(old, ignored);
    if (fs::exists(game, ignored))
        fs::rename(game, old, error);
    if (!error)
        fs::rename(made, game, error);
    if (error)
    {
        Say("The old files of the game could not be replaced. Close the game, then try again.");
        return 1;
    }
    fs::remove_all(old, ignored);
    NoteCopy(note, source);
    Say("progress 1 Installed");
    return 0;
}
