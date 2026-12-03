QUANTUM LEAGUE - LOCAL SERVER WITH BOTS
=======================================
(Русский текст — ниже.)

The official Quantum League servers are shut down. This package runs a server with bots
on your own PC, so you can play 1v1 and 2v2 matches again.

REQUIREMENTS
* Windows 10 or 11 (64-bit).
* Steam and Quantum League installed (in Steam it is called TimeWatch). Start the game
  from Steam once, so Steam installs everything it needs.
* Nothing else to install.

HOW TO PLAY
1. Unpack the archive into any folder you can write to (e.g. Documents or the Desktop;
   not Program Files).
2. Run QLLocal.exe. (Language: English / Русский at the top.)
3. Pick a map ("Random map" = a new map every match) and the number of rounds.
4. Press Play. The launcher:
   - finds the game in your Steam libraries;
   - once, creates TimeWatchHost-Win64-Shipping.exe in the game folder (a copy of the
     game for the server; your game itself is not modified);
   - starts the server with bots (minimized and muted);
   - starts the game.
5. In the game press Play and pick a casual 1v1 or 2v2 match. After a match the next
   one starts by itself, on another map.
6. Close the game and the server stops. You can close the launcher window too.

The map and the number of rounds can be changed in the launcher while you play: the
change applies from the next match.

EXPERIMENTAL LAN TEST
The source build adds "Host a LAN match" and "Join a LAN match" modes. Both roles request
Unreal's Null online subsystem and IP net driver; the host plays in the visible listen-server
window. A second PC starts Join and enters the host PC's private IPv4 address. Both PCs must
be on the same LAN or VPN, and the host may need to allow UDP port 7777 through Windows
Firewall. This path is experimental and has not been verified with two real PCs. The joining
client still starts through the normal game/Easy Anti-Cheat launcher; this does not disable
EAC, and the Null setting alone does not prove that all Steam components are unused.

EXPERIMENTAL NO-STEAM DIAGNOSTIC
Close Steam and choose "Probe without Steam (experimental)". It uses a separate profile at
%LOCALAPPDATA%\QLLocalSteamlessTest with Unreal's Null/IP settings. The launcher does not
start Steam, but the game's/EAC's own startup may still start or require it. This is a test
of feasibility only; it does not create a playable match and does not change game files.

PROBLEMS
* "Game not found": point the launcher to the game folder (the one with Launch_Game.exe).
* "No write access to the game folder": run QLLocal.exe once as administrator.
* An antivirus complains about QLLocal.exe or qlhost.dll: the launcher loads the bot
  libraries into the server process (not into your game); antiviruses sometimes find
  that suspicious. Add the folder to the exceptions.
* The game hangs on "Connecting to Steam" for a while: wait, or restart Steam.
* Something else: send launcher.log from this folder and the server logs from
  %LOCALAPPDATA%\TimeWatchHost (host.log, qlhost.log).

YOUR OWN BOT LOGIC
The bots are a Lua script: ue4ss\Mods\QLBot\Scripts\bot.lua. Copy user.example.lua there
to user.lua and change settings or add your own logic; it reloads as soon as you save,
even during a match. Documentation: docs/BOT_SCRIPTING.md in the source repository.

FILES
QLLocal.exe        the launcher (the game backend is built in)
match.ini          match settings (map, rounds, loop length, clones)
qlhost\qlhost.dll  server-side fixes (matches with bots, 2v2, map rotation)
ue4ss\             UE4SS (MIT) and the bot mod ue4ss\Mods\QLBot
data\catalog.json  characters and items (all unlocked)
player_save.json   your local profile (created on the first start)


QUANTUM LEAGUE — ЛОКАЛЬНЫЙ СЕРВЕР С БОТАМИ
==========================================

Официальные серверы Quantum League закрыты. Эта сборка запускает на вашем компьютере
сервер с ботами, и вы снова можете играть матчи 1 на 1 и 2 на 2.

ЧТО НУЖНО
* Windows 10 или 11 (64-бит).
* Steam и установленная Quantum League (в Steam она называется TimeWatch). Хотя бы раз
  запустите игру из Steam, чтобы Steam доустановил всё нужное.
* Больше ничего устанавливать не нужно.

КАК ИГРАТЬ
1. Распакуйте архив в любую папку с правом записи (например, «Документы» или рабочий
   стол; не в Program Files).
2. Запустите QLLocal.exe. Язык выбирается вверху окна (English / Русский).
3. Выберите карту («Случайная карта» — новая карта каждый матч) и число раундов.
4. Нажмите «Играть». Лаунчер сам найдёт игру, один раз создаст в её папке служебный
   TimeWatchHost-Win64-Shipping.exe (копию игры для сервера; сама игра не меняется),
   запустит сервер с ботами (свёрнутым и без звука) и игру.
5. В игре нажмите «Играть» и выберите обычный матч 1 на 1 или 2 на 2. Следующий матч
   начнётся сам, на другой карте.
6. Закройте игру — сервер остановится сам.

Карту и число раундов можно менять в лаунчере прямо во время игры — со следующего матча.

ПРОБЛЕМЫ
* «Игра не найдена» — укажите папку игры (в ней лежит Launch_Game.exe).
* «Нет прав на запись в папку игры» — один раз запустите QLLocal.exe от имени администратора.
* Антивирус ругается на QLLocal.exe или qlhost.dll — лаунчер подгружает библиотеки ботов
  в процесс сервера (не в вашу игру). Добавьте папку в исключения.
* Игра долго висит на «Подключение к Steam» — подождите или перезапустите Steam.
* Другое — пришлите launcher.log из этой папки и логи сервера из
  %LOCALAPPDATA%\TimeWatchHost (host.log, qlhost.log).

СВОЯ ЛОГИКА БОТОВ
Боты — это Lua-скрипт ue4ss\Mods\QLBot\Scripts\bot.lua. Скопируйте рядом user.example.lua
в user.lua и меняйте настройки или добавляйте свою логику: файл подхватывается сразу после
сохранения, даже во время матча. Документация — docs/BOT_SCRIPTING.md в репозитории.

EXPERIMENTAL NO-STEAM DIAGNOSTIC
Close Steam and choose "Probe without Steam (experimental)". It uses a separate profile at
%LOCALAPPDATA%\QLLocalSteamlessTest with Unreal's Null/IP settings. The launcher does not
start Steam, but the game's/EAC's own startup may still start or require it. This only checks
whether the client can start and reach the local backend; it does not host a playable match.

CUSTOM PLAYER NAME
The Player name field controls the display name returned by the local fake backend. Steam's
platform identity remains a separate part of the game client.
