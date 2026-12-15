Sintools {version}
========================

Four OBS docks in one plugin:

- Chat+: your Twitch and Kick chat in one dock, with moderation (delete, timeout, ban), an
  activity feed (follows, cheers, hype trains and more) and a chat sound that only you hear.
- Stream Info: change your title, category and tags on Twitch and Kick at once.
- Multistream: stream to more platforms at the same time, without encoding again.
- Ads: run an ad on Twitch and Kick at once, and see when Twitch's next auto ad is.

Needs: OBS Studio 32 or newer on Windows 10 or 11.

The easy way to install it is the installer. This zip is for installing it by hand.


Install by hand
---------------
1. Close OBS.
2. Copy the sintools folder from this zip into
       C:\ProgramData\obs-studio\plugins
   (Make the plugins folder if it isn't there. Windows may ask for permission: click Continue.)
   You should end up with C:\ProgramData\obs-studio\plugins\sintools\sintools.dll.
   If you have the older separate plugins (streaminfo, multistream or ears folders there),
   delete them: Sintools replaces them.
3. Open OBS. The docks are in the Docks menu, under Sintools. In the Tools menu,
   "Sintools: Settings" opens the settings page, where you sign in with Twitch or Kick.

To update, close OBS and replace the sintools folder with the new one. (Installed this way,
the settings page can't update it by itself: it tells you when there's a new version.)
To uninstall, close OBS and delete C:\ProgramData\obs-studio\plugins\sintools. (Installed
with the installer, it uninstalls from the settings page instead: Uninstall, at the bottom.)


Good to know
------------
- The settings page saves as you go: there's no Save button.
- Sign-in goes through sindruid.com, which keeps the app keys. Your tokens are stored on your PC,
  encrypted for your Windows user.
- The chat sound plays on OBS's monitoring device only, so your stream doesn't hear it.


License
-------
See SOURCE.txt and LICENSE.txt.
