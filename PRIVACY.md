# CosyVR Viewer Privacy Policy

Effective date: December 8, 2026

CosyVR Viewer is a free and open-source Third-Party Viewer for the Second Life® virtual
world. It is developed by calidarius (Second Life) / cosyvrcat (GitHub). This software is
not provided or supported by Linden Lab, the makers of Second Life.

This policy explains what data the viewer and the purchase verification system handle.
The short version: **the viewer collects nothing for us.** We only keep the minimum needed
to confirm a Marketplace purchase and give you access to downloads.

## 1. The viewer

**No telemetry to us.** The viewer sends no analytics, usage statistics or crash reports
to us. It has no automatic update check.

**Linden Lab.** When you log in, the viewer connects to Second Life's servers like any
other viewer. Like every Second Life viewer, it also sends Linden Lab hardware identifiers
when you log in and, while you are logged in, periodic viewer statistics: performance
figures such as frame rate, your computer's hardware and operating system, and hardware
identifiers. This data goes only to Linden Lab, not to us or to the Firestorm project, and
is handled by Linden Lab under its own privacy policy: https://lindenlab.com/privacy

**Login screen.** For Second Life, the login screen is a page bundled with the viewer. It
loads nothing from the internet and contains no tracking. (OpenSim grids show their own
login pages.)

**No connections to the Firestorm project.** CosyVR Viewer is based on the Firestorm
Viewer but sends no data to Firestorm's servers. A few exceptions happen only if you choose
them: if you switch client tags to "download" in Preferences, the tag list is downloaded
from Firestorm's server; the Help key (F1) opens the Firestorm wiki in your browser; if
you turn on the Second Life grid status news at login (off by default), it is loaded from
Firestorm's server; and for OpenSim grids, the grid builder on the login screen loads a
page from Firestorm's server.

**VR data.** Head and controller tracking data from your headset is processed only on
your computer. It is not recorded or sent anywhere. Second Life receives only the usual
camera, movement and pointing updates that every viewer sends; the VR laser pointer works
like a mouse pointer. The tracking data itself comes from your OpenXR runtime (for example
Virtual Desktop, Meta Quest Link or SteamVR), which has its own privacy policy.

**Stored on your computer only.** Settings, chat logs and transcripts (if you turn them
on), the cache, VR screenshots, the viewer's log file and your saved login are stored only
on your computer, in your user profile folders. We never receive them. Uninstalling the
viewer and deleting those folders removes them.

**Saved login.** If you turn on "Remember password", the viewer stores a hash of your
password, not the password itself, scrambled with a key tied to your computer. This is not
strong encryption: anyone with access to your Windows account could recover it and use it
to log in. On a shared computer, leave "Remember password" off. The hash is sent only to
the login server of the grid you choose (Linden Lab for Second Life).

**Connections you start yourself.** Some features contact other services only when you
use them:
- Media and music on a parcel come from addresses chosen by the parcel owner. Auto-play
  is off by default.
- The built-in web browser and web links open the sites you choose.
- Chat translation contacts the translation service you select (Azure, Google or DeepL),
  only if you turn it on and enter your own key. Your chat text is sent to that service.
- Help links open the Firestorm wiki.

Those services have their own privacy policies.

## 2. Purchase verification (Discord)

When you buy CosyVR Viewer on the Second Life Marketplace, the Marketplace sends the seller
a sale notification e-mail. Our verification system reads it and stores:

- the order number,
- the recipient's avatar name (the person who received the purchase),
- the item name and price in L$,
- when you verify in Discord: your Discord user ID,
- the time the order was recorded and verified.

We do **not** store your avatar UUID, your IP address, your Discord username or the
e-mail itself.

**Why:** to confirm that an order number is real, to make sure each order unlocks only one
Discord account, and to give that account the Supporter role and access to downloads.

**Where:** a Cloudflare database (Cloudflare D1, Eastern Europe region). The system's
technical logs contain only order numbers and error messages, never names or e-mail
addresses; Cloudflare deletes them automatically within 7 days. Discord processes your
Discord account data under its own privacy policy.
A copy of each sale notification e-mail stays in the seller's e-mail inbox.

**How long:** We keep the record as long as you have Supporter access, so that your
access can be restored if needed. You can ask us to delete it at any time (see section 4).
Deleting it removes your Supporter role.

**Download links.** When you use `/download` in Discord, the bot gives you a personal link
that works for 6 hours. For each link we store: your Discord user ID, which installer the
link is for, and when the link was created and expires. We do this so that a link that has
been shared publicly can be traced and switched off. We do **not** store your IP address,
your browser details, how many times you downloaded, or whether the download finished.
The installers are stored in Cloudflare R2 (Eastern Europe region) and the link records
in the same Cloudflare database as above. We keep these records together with your purchase record, and delete
them on the same request (see section 4).

We never sell or share this data, and we do not use it for marketing.

## 3. The Discord server

The CosyVR Discord server is run on Discord. Messages you post there are visible to other
members and are handled by Discord under its privacy policy:
https://discord.com/privacy

## 4. Your choices and contact

To ask what we hold about you, or to have it deleted, contact us by either:
- the CosyVR Discord server, or
- an IM or notecard to **calidarius** in Second Life.

Please include your order number or avatar name. We will answer within 30 days.

## 5. Changes

If this policy changes, the new version will be published at this address with a new
effective date and announced in the Discord server.

Second Life and SL are trademarks of Linden Research, Inc. CosyVR Viewer is not affiliated
with or sponsored by Linden Research.
