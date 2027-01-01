"""What may be opened without the right to transmit.

New firmware has "txlock", which refuses every transmission in the transmitter itself, so
these lists only matter on firmware without it. tests/test_policy.py compares them with the
firmware sources.
"""

from __future__ import annotations

# Ids of the apps that are part of the firmware (NavigationView::appList).
INTERNAL_APPS = frozenset(
    """
    recon capture replay lookingglass audio adsbrx aprsrx aisrx odidrx ehs_rx flex_rx fmradio
    rds_rx sstvrx wifi_rx analogtv protoview antplus_rx fpv_rx ft8_rx gsm_rx horus_rx
    iridium_rx lte_rx nr_rx scanner spec_an tempest_rx tetra_rx umts_rx vdl2_rx wefax_rx blerx
    pocsag radiosonde search subghzd weather bletx ooktx rdstx touchtune flippertx antplus_tx
    aprs_tx flex_tx siggen spainter microphone subghz_chat fileshare antenna_length filemanager
    freqman iqtrim notepad app_manager
    """.split()
)

# Apps that start the transmitter. Several are not listed as TX or TRX: Recon can repeat what
# it receives, and Replay, Remote, Battleship, Cart Lock and WAV Viewer transmit too.
TX_APPS = frozenset(
    """
    adsbtx adult_toys_controller antplus_tx aprs_tx battleship bht_tx blespam bletx coasterp
    cvs_spam epirb_tx fileshare flex_tx flippertx gps_tx gpssim hopper jammer keeloqtx keyfob
    kiss_tnc lcr lge mdc_tx microphone morse_tx morseradiotx ook_editor ookbrute ooktx p25_tx
    pocsag_tx rdstx recon remote replay rtty_tx same_tx satellite_tx secplustx
    shoppingcart_lock siggen soundboard spainter sstvtx subghz_chat touchtune tpmstx tv_tx
    two_tone_pager view_wav vor_tx wifi_tx
    """.split()
)

# Titles of the screens of those apps.
TX_TITLES = frozenset(
    {
        "2-Tone TX", "ADS-B TX", "ANT+ TX", "APRS TX", "Adult Toys", "BHT TX", "BLE Comm",
        "BLE TX", "BLESpam", "Battleship", "Bug.K", "BurgerPgrTX", "CVS Spam", "Cart Lock",
        "Chat Config", "EPIRB TX", "Edit Button", "FLEX Params", "FLEX TX", "File Share",
        "FlipperTx", "GPS L1 TX", "GPS Sim TX", "Hopper", "Jammer TX", "KISS TNC", "KeeLoqTX",
        "Key fob TX", "LGE tool TX", "MDC-1200 TX", "Microphone", "Morse TX", "Morse Tx",
        "OOK TX", "OOKBrute", "OOKEditor", "P25 TX", "POCSAG TX", "RDS TX", "RTTY", "Recon",
        "Remote", "Replay", "SAME TX", "SSTV TX", "Satellite TX", "Security+", "Signal gen",
        "Soundbrd TX", "Spec.Painter", "SubGhz Chat", "TEDI/LCR TX", "TPMS TX", "TV TX",
        "TouchTunes", "VOR TX", "WAV viewer", "Wi-Fi TX",
    }
)  # fmt: skip

# Receivers whose title is that of a transmitter, or the same once the status bar shortens it.
RX_TWINS = {
    "2-Tone RX": "two_tone_rx",
    "ADS-B RX": "adsbrx",
    "EPIRB RX": "epirb_rx",
    "Morse": "morse_radio",
    "Morse Practice": "morse_practice",
    "POCSAG Config": "pocsag",
    "POCSAG RX": "pocsag",
    "RTTY": "rtty_rx",
    "SignalHunter": "signal_hunter",
    "SubGhzD": "subghzd",
    "Wi-Fi RX": "wifi_rx",
}

# These only disturb other people's equipment. They can still be opened by hand.
NEVER = {"jammer": "Jammer", "blespam": "BLESpam"}
NEVER_TITLES = frozenset({"Jammer TX", "BLESpam"})

# These erase data or end the serial connection, so they need the administration tools.
ADMIN_APPS = {
    "sd_wipe": "erases the SD card",
    "hard_reset": "erases all settings",
    "sdusb": "takes the USB port away from this server",
    "debug_pmem": "edits the persistent memory",
}
ADMIN_TITLES = frozenset({"Wipe SD Card", "Hard Reset", "Flash Utility", "SD over USB", "HackRF mode", "P.Mem Mgmt", "DebugPMem", "Memory Dump"})
ADMIN_TILES = frozenset({"Reboot"})  # Does it at once, without a screen of its own.
ADMIN_BUTTONS = frozenset({"Write"})  # Of the editors of chip registers, whose screens have no title.

# Reading the text of a list without entries stops firmware without txlock ("Out of Memory").
# The list of stations of DAB+ RX is empty until it receives one.
UNREADABLE_APPS = frozenset({"dab_rx"})


# Menu whose title is the start of another one, DebugPMem.
WHOLE_TITLES = frozenset({"Debug"})


def _cut(title: str, titles: frozenset[str]) -> bool:
    """The status bar shortens a long title to make room for its icons."""
    return title in titles or (len(title) >= 5 and title not in WHOLE_TITLES and any(t.startswith(title) for t in titles))


def can_transmit(app_id: str, category: str) -> bool:
    return category in ("TX", "TRX") or app_id in TX_APPS


def app_refusal(app_id: str, category: str, transmit: bool, admin: bool) -> str | None:
    if app_id in NEVER:
        return f"{NEVER[app_id]} only disturbs other people's equipment, so this server does not open it."
    if app_id in ADMIN_APPS and not admin:
        return f"'{app_id}' {ADMIN_APPS[app_id]}. The owner has to start the server with --allow-admin for it."
    if can_transmit(app_id, category) and not transmit:
        return f"'{app_id}' can transmit. The owner has to start the server with --allow-transmit for it."
    return None


def screen_refusal(title: str, app_id: str | None, transmit: bool, admin: bool, buttons: frozenset[str] = frozenset()) -> str | None:
    """Whether input on a screen has to be refused, by its title and its buttons."""
    if _cut(title, NEVER_TITLES):
        return f"'{title}' only disturbs other people's equipment."
    if not admin and (_cut(title, ADMIN_TITLES) or buttons & ADMIN_BUTTONS):
        return f"'{title or 'This screen'}' can erase data, stop the device or end the connection."
    if transmit or _cut(title, frozenset(t for t, app in RX_TWINS.items() if app == app_id)):
        return None
    if _cut(title, TX_TITLES):
        return f"'{title}' can transmit and transmitting is not allowed."
    return None
