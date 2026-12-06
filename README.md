# GuildWindow

Eigenes Gildenmenue fuer Guild Wars 1 als GWToolbox-Plugin (ImGui).

## Funktionen

- Mitgliederliste mit Online-Status, Suche, Filter "Nur online" und Sortierung
- Fluestern, In Gruppe einladen, Namen kopieren (Rechtsklick oder Buttons)
- Gildeninfo: Rang, Wertung, Qualifikations- und Buendnispunkte, Nachricht des Tages
- Zur Gildenhalle reisen

Einladen, Befoerdern und Kicken bleiben im Originalfenster.

## Einbinden

Ordner nach `plugins/GuildWindow` im GWToolboxpp-Repository kopieren und in `cmake/gwtoolboxdll_plugins.cmake` eintragen:

    add_tb_plugin(GuildWindow)

Bauen:

    cmake --preset=vcpkg
    cmake --build build --config RelWithDebInfo --target GuildWindow

Die entstandene `GuildWindow.dll` in den Plugins-Ordner von GWToolbox kopieren.

## Offen

- Zuordnung der `member_type`-Werte zu Anfuehrer/Offizier/Mitglied (Rohwerte ueber die Plugin-Einstellungen sichtbar)
- Tab "Einladungen" und "zuletzt online"
