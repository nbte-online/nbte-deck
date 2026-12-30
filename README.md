# App Installer (Deck)

![Add apps in iDrive: the "Show:" filter row and the app list](screenshot.png)
![An app card: every action has its own icon](card.png)

Ukrainian: [README.uk.md](README.uk.md)

Open App Installer in ConnectedDrive to browse apps, install one or update it.
You can also send a request from the website and approve it on the car screen.
The package is called Deck. The separate Apps row opens the installed apps.

## Status (2026-12-20)

- Car (2026-12-18, F30, 1.6.19). The owner reported crashes with custom home cards
  and English buttons with the HMI set to Russian. Version 1.6.22 turned those cards off by default.
- In the emulator on 2026-12-18, Add apps opened and two Back presses returned to the menu.
- Emulator (2026-12-20, 1.6.35). The experimental home screen held nine cards.
- Emulator (2026-12-20, 1.6.36). A Remove request sent from a computer with the screen closed
  opened the pop-up; Open App Installer led to Approve and Deny, Back closed it. Not yet on a car.
- No car check recorded for the native lists or the 1.6.35 home screen changes.

## How it works

Settings opens a native iDrive list with icons, the paired device count, the home card chosen for app
widgets (a native radio list) and connection status. You can edit the main menu, open How to or forget all devices by pressing twice
within five seconds. Pair new device is also on the main screen.

- Add apps starts with one filter row, "Show: nbte.online apps" or "Show: Community apps": a press shows the other
  source (1.6.39; before, Official and Community tabs). Its icon is two arrows, and every action row (Install,
  Update, Open, Remove, Back, Restart iDrive) has an icon in the style of the app tiles. Open an app's card to see
  its actions.
  Installed apps have Update and Remove actions. Confirm removal with a second press. While an app is being
  installed or updated its button shows the progress ("Updating 15%"), then "Installed" or "Updated".
- The **More themes** button of the Themes app opens the same list with themes only (1.6.51).
- Engine Monitor's logs marked *Send to nbte.online* go to the car owner's account on the site (1.6.52). App Installer
  serves only that folder and only names Engine Monitor makes; a sent log moves to `sent/`. In the emulator.
- Settings > App store view switches Add apps between the list and tiles (1.6.42). Tiles are a page with an icon, a
  name and a status per app, shown by the Browser app; a press opens the same native card, which does the work. The
  Options button on the page leads to Settings. Without Browser or its engine Add apps stays a list. The choice is
  kept in `/var/opt/nbtdeck/store-view.txt`.
- A USB keyboard can type into the text fields of iDrive: `usb_keyboard=1` in `/var/opt/nbtdeck/deck.conf`, then restart
  iDrive (1.6.45, off by default). Backspace deletes one character, Ctrl+Backspace all, Enter is OK. The keyboard is read
  only while a text field is on screen, and the field stays locked while driving, as with the knob. What you type is
  never logged. Tried only in the emulator so far, with a letter field; phone and navigation fields wait for the car.
- A new app can start without a restart: `hot_load=1` in `/var/opt/nbtdeck/deck.conf` (1.6.42, off by default). Deck
  then asks the running HMI to load it, with its own message PluginLoad sent by `hudsend`, and the card offers Open at
  once. Only an app this HMI has not loaded since the start is loaded so; an update, a removal, or a load that failed or
  took over 20 s still ends with Restart iDrive. An app without a plugin library (a web app, Diag) never needs a
  restart to be installed. Checked in the emulator on 2026-12-24 with one app; not yet on a car.
- Running, the last row of Apps (1.6.42), lists the apps that have a process now, with their memory and CPU share,
  and the free memory of the unit. Press an app twice to stop it (SIGTERM, then SIGKILL after 3 s). It starts again
  when you open it, or with iDrive. App Installer cannot be stopped here, because it draws this list.
- BACK on the home screen can open Running too. The stock HMI goes to the previous screen with BACK; only when there
  is none, and the key would do nothing, Running opens. It is off by default. To turn it on, run
  `echo on > /var/opt/nbtdeck/home-back.txt` on the unit and restart iDrive; delete the file to turn it off.
- When the owner opens the car on nbte.online, or a paired device asks for its status, the answer has the fuel, the
  range and the mileage too (1.6.43), if the car sent them in the last three minutes. Fuel and range are checked in the
  emulator, the mileage not yet.
- For local pairing compare the six digits on the device and in iDrive.
  Press Approve if they match. Deny rejects the request.
- For a queue, check the selected items before pressing Approve.
  Each selected request from that client can run once without a second prompt.
- With internet access, `deck-qnx` polls for install, update and removal requests.
  Website requests also need approval in iDrive.
- Since 1.6.36 a request that arrives while App Installer is closed opens a pop-up:
  "A request waits for Approve", the request itself and Open App Installer. The button
  opens the screen with Approve and Deny. Back closes the pop-up and the request keeps waiting.
  Each request shows the pop-up once.
- Since Deck 1.6.32 and Apps 0.5.4 the HMI draws the lists by default.
  The daemon supplies the rows. The plugin handles selection and focus.

## Owner settings

`/var/opt/nbtdeck/deck.conf`

- `addapps_view=native` uses the iDrive list. Since 1.6.33 an old `grid` value also selects it.
- `overlay` draws the older icon grid and `list` draws plain rows over the HMI.
- `approve_popup=0` switches the pop-up off (it is on by default).
- `notify_popup=0` switches off the pop-ups of other apps (1.6.38+): an app writes one line with `nbte notify` or `nbte_notify.h`, App Installer shows it with an Open button once.
- An empty `cloud_host=` switches off online requests. The daemon reads this file at startup.

## Files on the head unit

`/var/opt/hmi/data/ID5/Plugins/Deck/`

- `Deck` loads the screen described in `Deck.xml`.
- `Deck.manifest` registers the plugin with the HMI.
- `nbtapp.ini` describes the app and `version.txt` gives the package version (1.6.37).
- `deck-qnx` handles requests and `addapps-qnx` draws the optional overlay.
- `keyboard-qnx` reads the USB keyboard while a text field is open (`usb_keyboard=1`).
- `deck.defaults.conf` supplies defaults.
- `Deck_ALL_Images.zip` and `Deck_ALL_Texts.zip` hold icons and button labels.

In RAM, `/dev/shmem/nbtdeck/screen.txt` holds status lines and `hmi_lang` records the HMI language.

## Build

From `apps/deck/` run

```bash
./build.sh
```

The script stages the package in `../../packages/Deck/`.
It also builds `build/deck-host` for local tests. `tests/test_deck.py` covers pairing,
denied requests, installation, updates, rollback and removal.

## Used libraries and assets

- The nbte SDK in `vendor/nbte` provides the HMI interface ([MIT](vendor/nbte/c/LICENSE)).
- `vendor/netlink/nl_core.c` is shared with NetLink. Its source lists no separate licence.
- `res/make_images.py` builds the icon archive from `src/aa_icons.h`.
- `res/make_texts.py` generates the button texts.

## Contact

Questions, ideas, bug reports: info@nbte.online. Install the apps on your car: [nbte.online](https://nbte.online).
