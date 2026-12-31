// The saves of the Steam version (Game tab): two buttons, the saves from there onto the memory card and the card's saves to there. The game's own
// program does it (engine steam_saves.cpp, "--steam-import" and "--steam-export": it runs for a moment, with no window, and not while a game has
// the card) and says what it did in one line of numbers; the words are here. A folder chosen by hand stays in launcher.ini ("steam_saves"), once
// the game's program has found the Steam version's saves in it.
#ifndef STEAM_PATIENCE   // (a test does not wait for a minute)
#define STEAM_PATIENCE 60000
#endif
static const ULONGLONG steam_patience = STEAM_PATIENCE;
static std::wstring g_steam_shown;   // what the folder's row shows
static std::wstring steam_folder() {
    std::string raw;
    return ini_get_raw(read_text(launcher_ini()), "steam_saves", raw) && !raw.empty() && raw != "auto" ? from_utf8(raw) : std::wstring();
}
static void keep_steam_folder(const std::wstring &folder) {   // empty: found by itself again
    write_text(launcher_ini(), ini_set(read_text(launcher_ini()), "steam_saves", "steam_saves = " + (folder.empty() ? std::string("auto") : to_utf8(folder))));
}
// Runs the game's program with that and waits for it (a minute at the most). What it said goes to a log. ended: it did, by itself
struct SteamAnswer { bool started = false, ended = false; DWORD code = 1; std::string text; };
static std::wstring steam_log() { return saves_dir() + L"\\logs\\steam_saves.log"; }
static SteamAnswer steam_run(const std::wstring &args) {
    make_dirs(saves_dir() + L"\\logs");
    SteamAnswer a;
    Proc p;
    if (!exists(game_program()) || !start_proc(p, game_program(), args, {L"PS2_STEAM_SAVES=" + g_dir + L"\\assets\\saves\\steam.txt", L"PS2_SAVE_NAMES=" + g_dir + L"\\assets\\saves\\saves.txt"}, false)) return a;
    a.started = true;
    const ULONGLONG until = GetTickCount64() + steam_patience;
    while (!drain(p) && GetTickCount64() < until) Sleep(10);
    a.ended = WaitForSingleObject(p.process, GetTickCount64() < until ? 5000 : 0) == WAIT_OBJECT_0;
    if (!a.ended) TerminateProcess(p.process, 1), WaitForSingleObject(p.process, 5000), drain(p);
    GetExitCodeProcess(p.process, &a.code);
    CloseHandle(p.process), CloseHandle(p.out);
    a.text = p.text;
    write_text(steam_log(), a.text);
    return a;
}
static std::wstring steam_folder_arg(const std::wstring &folder) {   // (a backslash before the quote would take it along)
    return folder.empty() ? folder : L" --steam-folder " + q(folder.back() == L'\\' ? folder + L"." : folder);
}
static SteamAnswer steam_exchange(const wchar_t *what) {
    return steam_run(what + (L" --memcard " + q(saves_dir() + L"\\ffx.ps2")) + steam_folder_arg(steam_folder()) + (g_set.steam_newest ? L" --newest" : L""));
}
static std::map<std::string, int> steam_numbers(const SteamAnswer &a) {   // of its one line; empty: it did not say it
    std::map<std::string, int> out;
    size_t at = a.text.rfind("steam done ");
    const bool done = at != std::string::npos;
    if (!done && (at = a.text.rfind("steam failed ")) == std::string::npos) return out;
    out["done"] = done;
    char name[32];
    int value = 0, n = 0;
    for (const char *s = a.text.c_str() + at + (done ? 11 : 13); std::sscanf(s, "%31s %d%n", name, &value, &n) == 2; s += n) {
        out[name] = value;
        if (s[n] != ' ') break;   // (the end of the line)
    }
    return out;
}
static std::vector<std::wstring> steam_named(const SteamAnswer &a, const char *what) {   // its lines that begin with that word
    std::vector<std::wstring> out;
    std::istringstream lines(a.text);
    for (std::string line; std::getline(lines, line);)
        if (line.rfind(what, 0) == 0) out.push_back(from_utf8(line.substr(std::strlen(what), line.find_last_not_of('\r') + 1 - std::strlen(what))));
    return out;
}
static int steam_say(const std::wstring &text, UINT kind) { return MessageBoxW(g_win, text.c_str(), L"FFX Recomp", kind); }
static const wchar_t *steam_not_built() { return T(L"The game has to be built first: press Play once, then come back here.", L"Primeiro é preciso construir o jogo: carrega em Jogar uma vez e volta aqui."); }
static void steam_hung() {
    steam_say(std::wstring(T(L"There was no answer for a minute, so it was stopped. No save is damaged by that.\n\nWhat it said is in:\n", L"Não houve resposta durante um minuto e foi parado. Nenhum save se estraga com isso.\n\nO que disse está em:\n")) + steam_log(), MB_ICONWARNING);
}
static void steam_did_not(int why) {
    if (why == 3) steam_say(T(L"The game is running with this memory card. Close the game first, then try again.", L"O jogo está aberto com este cartão de memória. Fecha o jogo primeiro e tenta outra vez."), MB_ICONINFORMATION);
    else steam_say(std::wstring(T(L"That did not work.\n\nWhat went wrong is in:\n", L"Não funcionou.\n\nO que falhou está em:\n")) + steam_log(), MB_ICONWARNING);
}
static std::wstring pick_steam_folder() {
    IFileOpenDialog *dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return {};
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dialog->SetTitle(T(L"The Steam version's saves (the folder with ffx_000)", L"Os saves da versão Steam (a pasta com ffx_000)"));
    std::wstring folder;
    if (SUCCEEDED(dialog->Show(g_win))) {
        IShellItem *item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) folder = path, CoTaskMemFree(path);
            item->Release();
        }
    }
    dialog->Release();
    return folder;
}
static bool choose_steam_folder() {   // asks until it is one with the Steam version's saves, or the player gives up; only then it is kept
    for (;;) {
        std::wstring folder = pick_steam_folder();
        if (folder.empty()) return false;
        while (folder.size() > 3 && folder.back() == L'\\') folder.pop_back();
        const SteamAnswer a = steam_run(L"--steam-find" + steam_folder_arg(folder));
        if (!a.started) return steam_say(steam_not_built(), MB_ICONINFORMATION), false;
        if (!a.ended) return steam_hung(), false;
        if (a.code == 0) return keep_steam_folder(folder), true;
        if (steam_say(T(L"There are no saves of the Steam version in that folder. The right one is called FINAL FANTASY X and has files like ffx_001 in it.\n\nChoose another?",
                        L"Nessa pasta não há saves da versão Steam. A certa chama-se FINAL FANTASY X e tem ficheiros como ffx_001.\n\nEscolher outra?"), MB_YESNO | MB_ICONQUESTION) != IDYES) return false;
    }
}
static void steam_saves(bool import) {
    if (!import && steam_say(T(L"Your memory card's saves go to the Steam version. What is written over is copied first.\n\nClose the Steam game before you go on.",
                               L"Os saves do teu cartão de memória vão para a versão Steam. O que for substituído é copiado antes.\n\nFecha o jogo da Steam antes de continuar."), MB_OKCANCEL | MB_ICONINFORMATION) != IDOK) return;
    std::map<std::string, int> r;
    SteamAnswer a;
    for (int turn = 0; turn < 2; ++turn) {
        a = steam_exchange(import ? L"--steam-import" : L"--steam-export");
        if (a.started && !a.ended) return steam_hung();
        r = steam_numbers(a);
        if (r.empty()) return void(steam_say(steam_not_built(), MB_ICONINFORMATION));   // (not there, or one from before this was in it: Play builds it anew)
        if (turn || (r["why"] != 1 && r["why"] != 2)) break;   // (Result::Why: the folder was not found, or is another one now)
        if (steam_say(T(L"The Steam version's saves were not found on this PC.\n\nDo you want to choose their folder?", L"Os saves da versão Steam não foram encontrados neste PC.\n\nQueres escolher a pasta?"), MB_YESNO | MB_ICONQUESTION) != IDYES || !choose_steam_folder()) return;
    }
    if (r["why"] == 4)
        return void(steam_say(std::wstring(T(L"The memory card's file cannot be used (damaged, or not a card). It was left as it is. Start the game once: it puts the last good copy back, if there is one.\n\nMore is in:\n",
                                             L"O ficheiro do cartão de memória não pode ser usado (danificado, ou não é um cartão). Ficou como estava. Abre o jogo uma vez: ele repõe a última cópia boa, se houver.\n\nMais em:\n")) + steam_log(), MB_ICONWARNING));
    if (!r["done"])
        return steam_did_not(r["why"]);
    wchar_t line[400];
    std::wstring text;
    const auto more = [&](int count, const wchar_t *what) { if (count) std::swprintf(line, 400, what, count), text += std::wstring(L"\n") + line; };
    if (r["added"] + r["updated"]) std::swprintf(line, 400, T(L"%d new, %d brought up to date.", L"%d novos, %d atualizados."), r["added"], r["updated"]), text = line;
    else text = T(L"Nothing new to bring over.", L"Nada de novo para passar.");
    more(r["kept_both"], T(L"Kept beside another save: %d.", L"Guardados ao lado de outro save: %d."));
    more(r["older"], T(L"Older than the other side's: %d.", L"Mais antigos do que os do outro lado: %d."));
    more(r["damaged"] + r["full"], T(L"%d left out (damaged, or no room).", L"%d de fora (danificados, ou sem espaço)."));
    more(r["failed"], T(L"%d could not be written.", L"%d não foram gravados."));
    if (r["damaged"] + r["full"] + r["failed"]) text += std::wstring(L"\n") + steam_log();
    if (import && r["added"] + r["updated"]) text += std::wstring(L"\n\n") + T(L"Load them in the game's own menu.", L"Carrega-os no menu do jogo.");
    const std::vector<std::wstring> unread = steam_named(a, "unread "), copies = steam_named(a, "copy ");
    for (size_t i = 0; i < unread.size(); ++i)
        text += (i ? L", " : std::wstring(L"\n\n") + T(L"Could not be read just now, and was left alone (open in another program, or only in the cloud): ", L"Não pôde ser lido agora e ficou como estava (aberto noutro programa, ou só na nuvem): ")) + unread[i];
    if (!copies.empty()) text += std::wstring(L"\n\n") + T(L"Older copies of saves that stay:", L"Cópias antigas de saves que ficam:");
    for (size_t i = 0; i < copies.size() && i < 16; ++i) {   // "card 3 2:15", or "ffx_006 2:15"
        const bool card = copies[i].rfind(L"card ", 0) == 0;
        const std::wstring one = card ? copies[i].substr(5) : copies[i];
        const size_t space = one.find(L' ');
        std::swprintf(line, 400, card ? T(L"Memory card, file %ls (time %ls)", L"Cartão de memória, ficheiro %ls (tempo %ls)") : T(L"Steam version, %ls (time %ls)", L"Versão Steam, %ls (tempo %ls)"), ((card && space < 2 ? L"0" : L"") + one.substr(0, space)).c_str(), one.substr(space + 1).c_str());
        text += std::wstring(L"\n") + line;
        if (i == 15 && copies.size() > 16) text += L"\n...";
    }
    if (!copies.empty()) text += std::wstring(L"\n\n") + T(L"Remove them? What is removed is kept in savefiles\\ffx.steam-backups.", L"Removê-las? O que for removido fica em savefiles\\ffx.steam-backups.");
    if (steam_say(text, (copies.empty() ? MB_OK : MB_YESNO | MB_DEFBUTTON2) | (r["failed"] || !unread.empty() ? MB_ICONWARNING : MB_ICONINFORMATION)) != IDYES || copies.empty()) return;
    a = steam_exchange(L"--steam-tidy");
    if (!a.ended) return steam_hung();
    r = steam_numbers(a);
    if (!r["done"] || r["failed"])
        return steam_did_not(r["why"]);
    std::swprintf(line, 400, T(L"Older copies removed: %d.", L"Cópias antigas removidas: %d."), r["copies"]);
    steam_say(line, MB_ICONINFORMATION);
}
static std::wstring steam_folder_shown() {
    const std::wstring f = steam_folder();
    return f.empty() ? std::wstring(T(L"Found by itself", L"Encontrada sozinha")) : f.substr(f.find_last_of(L"\\/") + 1);
}
