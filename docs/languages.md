# Languages

The language is picked under Settings > Language, and saved as `language` in the `[ui]` config section. The screen restarts in it. On `auto` it takes Fluidd's or Mainsail's language, restarting once when that has changed.

COSMOS builds are English only: they have no language setting, and leave out the translation code, language files and accented fonts.

Each language is a JSON file in `languages/`. The build puts them all inside the `happyscreen` binary (`src/languages.cpp`), so a new version brings its translations with it. The Android app has them as assets.

```json
{
  "_language": "Italiano",
  "Back": "Indietro",
  "Page {} / {}": "Pagina {} / {}"
}
```

- `_language` is the name shown in the dropdown.
- Each key is the English text from the code. A key with no entry shows in English.
- A name followed by a number uses the name's translation: `Extruder 0` becomes `Estrusore 0` from the `Extruder` key.
- `{}` placeholders must be kept, in the same order.

Only the active language is held in memory. It is read before the screen is built, so nothing on it has to be translated twice.

A language the program doesn't have can lie in a `languages/` folder beside the binary, as a JSON file. To try changes to one it has without building, give the copy a name of its own, such as `fr-test.json`, and another `_language`. A file with the name of a built-in one is ignored: versions up to 0.9.5 left theirs there.

## Adding a language

1. Copy `languages/it.json` to `languages/<code>.json`, and translate the values.
2. Run `python3 tools/check_languages.py`, which also runs in `make test`. It checks that keys and placeholders match.

Letters from U+00C0 to U+00FF (Western European), Romanian's Ă, ă, Ș, ș, Ț and ț, and Czech's Č, Ď, Ě, Ň, Ř, Š, Ť, Ů and Ž, and Polish's Ą, Ć, Ę, Ł, Ń, Ś, Ź and Ż in both cases are built in, and so is Cyrillic (`tools/make_ui_fonts.py`). For other alphabets, add their fonts as `languages/<code>-<size>.bin`, as Japanese has, or in `src/theme.cpp`; `tools/gen_accent_fonts.py` generates the current ones.

## Adding text to the code

Text passed to these LVGL calls is translated automatically by `src/i18n_hooks.h`: `lv_label_set_text`, `lv_label_set_text_fmt`, `lv_table_set_cell_value`, `lv_textarea_set_placeholder_text`, `lv_buttonmatrix_set_map`.

- Add the new English string as a key in `languages/it.json`. English needs no file: it is the text in the code.
- Text built with `fmt::format` needs `I18n::tr` on the format string, as the finished text won't match a key.
- Don't keep the pointer `I18n::tr` returns, since a switch frees it.
- For text that must not be translated, such as a hidden label holding a command, call the function in parentheses: `(lv_label_set_text)(obj, text)`.

## Limits

- Text built with `fmt::format` that's already on screen, like a page count, updates the next time its panel refreshes it.
- Printer data, Klipper messages and macro names aren't in the files. Anything that exactly matches a key is translated, so a macro named `Stop` would show as `Ferma`.
