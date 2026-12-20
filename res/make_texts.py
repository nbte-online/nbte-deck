#!/usr/bin/env python3
"""Build Deck_ALL_Texts.zip (Deck.manifest TextDBFile): <lang>.txt with "id=text" lines (PluginsCoded text DB).
Why: the HMI shows a plugin's char strings as Latin-1, so Cyrillic reaches a native screen only as a TextDB id.
The App Installer buttons are textIdModels 2313.. in Deck.xml (textId = the ids below); the HMI picks the text of
its own language. Only Russian has its own texts; other languages get English.
Usage: python3 res/make_texts.py [outdir]   (default: build/)
"""
import os
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
LANGS = {"de": "Deutsch", "en-UK": "English (UK)", "en-US": "English (US)", "es-ES": "Espanol",
         "es-US": "Espanol (US)", "fr-FR": "Francais", "fr-CA": "Francais (CA)", "it": "Italiano",
         "pt": "Portugues", "ru": "Russian"}
# textId: (English, Russian). The order is the button order of hmiState 650 in Deck.xml.
TEXTS = {
    1: ("Review queue", "Проверить очередь"),
    2: ("Approve", "Разрешить"),
    3: ("Deny", "Отклонить"),
    4: ("Cancel", "Отмена"),
    5: ("Add apps", "Добавить приложения"),
    6: ("Pair new device", "Подключить устройство"),
    7: ("Status", "Состояние"),
    8: ("Widgets card", "Карточка виджетов"),
    9: ("Contents of main menu", "Содержимое главного меню"),
    10: ("How to", "Как пользоваться"),
    11: ("Forget all devices", "Забыть все устройства"),
    # popup 760 (T34)
    12: ("A request waits for Approve", "Запрос ждёт подтверждения"),
    13: ("Open App Installer", "Открыть App Installer"),
    14: ("Settings", "Настройки"),
}


def texts_for(lang):
    """id -> text of one TextDB language file ("de", "en-UK", "ru", ...)."""
    ru = lang.split("-")[0] == "ru"
    return {text_id: pair[1] if ru else pair[0] for text_id, pair in TEXTS.items()}


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "..", "build")
    os.makedirs(out, exist_ok=True)
    path = os.path.join(out, "Deck_ALL_Texts.zip")
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        for lang, name in LANGS.items():
            body = "100000=%s\n" % name + "".join("%d=%s\n" % kv for kv in sorted(texts_for(lang).items()))
            info = zipfile.ZipInfo(lang + ".txt", date_time=(2026, 1, 1, 0, 0, 0))   # reproducible package bytes
            info.compress_type = zipfile.ZIP_DEFLATED
            z.writestr(info, body.encode("utf-8"))
    print("wrote %s" % path)


if __name__ == "__main__":
    main()
