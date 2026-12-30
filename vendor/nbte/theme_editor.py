"""What a theme editor in a browser needs from Python: the theme it begins with, and the check of the one it sends.

    parts("4FA8FF", "38E1FF")            what the editor draws and changes, as a dictionary for JSON
    name_problem(name)                   "letters", "long" or "": the program words it in the person's own language
    package, folder = checked(zip bytes, an empty folder)       ThemeError says what is wrong with the zip

Used by nbte.online (cloud/user_themes.py) and by the App Installer (nbt_mytheme.py), which works without internet.
Both use the same page code (installer/web/theme_file.js).
"""
import base64
import io
import json
import os
import zipfile

from nbte import theme, theme_package, theme_share, theme_starter

NAME_MAX = theme_package.MAX_FLAT_NAME - len("--base.theme")      # letters of a theme's id, see theme_share
SHOWN_PROBLEMS = 5


def start(accent=None, second=None):
    """(theme.json, its pictures) in two colours, "#RRGGBB" or "RRGGBB"; anything else is the default colour."""
    colours = []
    for text, usual in ((accent, theme_starter.ACCENT), (second, theme_starter.SECOND)):
        try:
            colours.append("#%06X" % (theme.parse_colour("#" + str(text or "").lstrip("#")) >> 8))
        except ValueError:
            colours.append(usual)
    package, files = theme_starter.starter("My theme", *colours)
    del package["preview"]                              # drawn when the theme is packed, from its real pictures
    return package, files


def parts(accent=None, second=None):
    """What the editor begins with: theme.json, its pictures, and the size of every picture there is."""
    package, files = start(accent, second)
    return {"theme": package, "files": {name: base64.b64encode(data).decode("ascii") for name, data in files.items()},
            "roles": {name: {"size": role.size, "alpha": role.alpha, "limit": role.limit}
                      for name, role in theme_package.ROLES.items()}}


def starter_zip(accent=None, second=None):
    """The starter theme as a zip, to change by hand: it passes the check as it is."""
    package, files = start(accent, second)
    files = {theme_package.THEME_FILE: (json.dumps(package, indent=2, ensure_ascii=False) + "\n").encode("utf-8"),
             "pictures.txt": theme_starter.pictures_text().encode("utf-8"), **files}
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as target:
        for name, data in files.items():
            target.writestr("my-theme/" + name, data)
    return out.getvalue()


def name_problem(name):
    """Why a name gives no usable file name on the head unit: "letters", "long", or "" when it does."""
    if not isinstance(name, str) or not name.strip():
        return ""                                           # the check of the theme itself says it better
    if not any(letter.isascii() and letter.isalnum() or theme_package.UKRAINIAN.get(letter) for letter in name.lower()):
        return "letters"
    return "long" if len(theme_package.slug(name)) > NAME_MAX else ""


def checked(data, folder, check_name=lambda name: None):
    """Unpacks the zip of a theme into the empty FOLDER and checks it: (theme.json, the folder it lies in), with a
    preview drawn when it brings none. CHECK_NAME may refuse the name first, with an error of its own."""
    try:
        theme_share.read_archive(data, folder)
        package, folder = theme_package.read(folder)
        check_name(package.get("name"))
        problems = theme_package.check(package, folder)
        if problems:
            raise theme_package.ThemeError("; ".join(problems[:SHOWN_PROBLEMS]))
        if not package.get("preview"):
            package["preview"] = theme_starter.PREVIEW
            with open(os.path.join(folder, theme_starter.PREVIEW), "wb") as handle:
                handle.write(theme_starter.draw_preview(package, folder))
    except (KeyError, TypeError, AttributeError, RecursionError) as error:             # a theme.json of odd types
        raise theme_package.ThemeError(type(error).__name__) from error
    return package, folder
