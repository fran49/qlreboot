# Third-party: UE4SS

The bots run as a Lua mod in [UE4SS](https://github.com/UE4SS-RE/RE-UE4SS) (MIT license),
which is injected into the local server process only (never into your game client).

To build a release, download **UE4SS v3.0.1** from its GitHub releases page
(the standard `UE4SS_v3.0.1.zip`, not the "zDEV" one) and unpack it so that you get:

```
third_party/ue4ss/UE4SS.dll
third_party/ue4ss/LICENSE
third_party/ue4ss/Mods/...        (the stock mods, mods.txt, mods.json)
```

The build replaces `UE4SS-settings.ini` and `Mods/mods.txt` with the ones in `data/` and adds
the bot mod from `mod/QLBot`. The `dwmapi.dll` proxy from the UE4SS archive is **not** used:
it would also load into the EasyAntiCheat-protected game client.
