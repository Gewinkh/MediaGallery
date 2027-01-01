# MediaGallery - Limitations

Where the app stops, and why. [FEATURES.md](FEATURES.md) says what it does; this
file is the counterpart. Each entry names what you notice, why it happens, and
what you can do about it.

What is simply *not built yet* is listed separately at the end, under
[Not built yet](#not-built-yet).

---

## Platform

**On Linux, each *Open with* starts a new window of the app.**
Why: the app does not hand files to an already running window (on macOS it does). If both windows
change tags in the same folder, the one that saves last wins; a setting changed in
both keeps the last value.
Workaround: open further files from the running window instead.

**With several files selected, *Open with* shows only one.**
Why: the file manager hands all of them to one start, and one start shows one file.
On Linux that is the first file; on macOS the files arrive one after another and the
window ends on the last.

**Some file types are missing from *Open with*.**
Why: the system's type list has no entry for them (for example `.ini`, `.conf` and
the app's own `.mgstore`). Files the desktop recognises as plain text still list
the app. On macOS this affects text files whose type the system does not know
(for example `.rs`, `.sql`, `.go`, `.toml`): other editors claim them the same way,
and the system would pick the default among them at random.
The other way round, on macOS *Open With* also lists the app for image, video and
text formats it cannot show (for example `.psd`); opening one shows only its folder.

**The frame rate setting works only in software mode and with Vulkan on Wayland.**
Why: with OpenGL the graphics driver paces the frames to the screen. The app's own
pacing was tried there and made scrolling less even, so it stays off; Vulkan outside
Wayland, Direct3D and Metal were not tried. A screen reports only its current
refresh rate, so "(max)" marks that one, not the highest mode the monitor could switch to.
Workaround: to save power on a fast screen with the graphics card, lower the
monitor's refresh rate in the system settings.

**With a lowered frame rate in software mode, the first step after scrolling starts from rest is sometimes uneven.**
Why: the desktop (on KDE, KWin, which puts every window's frames on the screen) sometimes
shows the first frame after a pause about two and a half refreshes after it has taken the
frame and signalled the app to go on, instead of about one. This delay is the
desktop's: the app has already delivered the frame, gets no word of when it appears, and so
cannot even out the step that follows: up to one uneven step each time scrolling starts
from rest.
Workaround: none in the app.

**With Vulkan, a lowered frame rate is less even than *Automatic*.**
Why: at 72 on a 144 Hz screen only 44-78 % of the frames in fast scrolling appear at
an even distance on the laptop screen (*Automatic*: usually above 80 %), because the app's timer and the
graphics driver do not always meet the same refresh. It draws half the frames and so
needs less power, which is why it can be chosen, but it is never switched on by itself.
Workaround: *Automatic* in *Settings ▸ General*.

**With Vulkan on a Linux laptop with two graphics cards, an external screen can show only about half its frames.**
Why: without the Intel Vulkan driver, Vulkan draws on the NVIDIA card, and every frame is copied
between the two cards. On a 144 Hz HDMI screen, fast scrolling in the gallery and in PDFs then
reached about 70 frames per second (OpenGL: about 135). With the Intel driver installed, Vulkan
normally draws on the Intel chip: 72-137 frames per second there, on the laptop screen 133-144.
An external screen stays behind the laptop screen even then: its socket is wired to the NVIDIA
card, so one copy remains, and the processor lowers its clock under light load.
Workaround: install the Intel Vulkan driver (Arch: `vulkan-intel`), or choose OpenGL in *Settings ▸ General*.

**MediaGallery does not choose the graphics card for Vulkan, the graphics driver does.**
Why: this is on purpose. On Linux, Mesa's *Device-Select* layer puts the card the desktop runs on
first; Arch installs it together with `vulkan-intel`. On a system without that layer, Vulkan may
draw on the NVIDIA card although an Intel chip is there, with the copies described above.
Workaround: install Mesa's Device-Select layer (Arch: `vulkan-mesa-implicit-layers`), or choose
OpenGL in *Settings ▸ General*.

**With Vulkan, the text editor shows slightly fewer frames in fast scrolling than the screen could.**
Why: since the app paces Vulkan itself, input appears sooner and the steps are more
even, but about 3 of 100 more refreshes than before get no new picture in long files
(about 84 % arrive evenly, 86 % before). Gallery and PDF are not affected. Measured on
the laptop's 144 Hz screen with KDE; other screen rates, slow scrolling, dragging the
divider and moving the window between screens were not measured with Vulkan.
Workaround: OpenGL.

**In software mode, slow scrolling one wheel notch at a time occasionally shows a late frame.**
Why: in the pause between two notches the system lowers the processor's speed to save power,
so the first frames after the next notch take up to twice as long to draw (up to about 5
instead of 2.5 ms); when the desktop's signal for the next frame also comes late,
one of them can miss its refresh. The app's own frame timing plays no part in it.
This is the system's normal power saving, and the app deliberately does not keep the
processor fast between inputs, which would cost extra power.
Workaround: the *Performance* power profile keeps the processor fast; with the automatic
frame rate, slow scrolling there showed no late frames in the tested views on the laptop's
144 Hz screen.

**In software mode, PDFs can scroll with only half the frames on an external 144 Hz screen.**
Why: with the *Balanced* power profile the system lowers the processor's speed when an app needs
little of it. Scrolling a PDF now needs so little that each frame takes about twice as long as it
could, and on the external screen the desktop then shows only every second refresh (about 72
instead of up to 130 frames per second). The app does not keep the processor fast on purpose.
Workaround: the *Performance* power profile, or OpenGL or Vulkan in *Settings ▸ General*.

**When the desktop shows fewer frames than the screen could, a mouse wheel notch moves PDFs, tables, HTML pages and lists in larger steps.**
Why: a notch covers its distance in 0.12 s at constant speed. If the desktop delivers only
every second or third refresh, as seen on an external 144 Hz screen (about 45 frames per
second), one notch over a full-height window shows about 60 pixels per frame, at most about
140, instead of about 20 on the laptop's screen. The app cannot make the desktop deliver
more frames, and a longer motion would let the view lag behind the wheel.
The gallery, the text editor, Word files and formatted Markdown move a quarter of that per notch, so their steps are a quarter as large.
Workaround: a lower *Scroll speed* in *Settings ▸ View* makes every step smaller.

**Turned slowly, one notch at a time, the view stands still between the notches.**
Why: each notch ends after 0.12 s and is not stretched towards the next one. Stretching cost
processor time during the pauses and gave no visible benefit.
Workaround: none needed; a faster turn runs without a stop.

**On Linux, videos are decoded by the processor, not the graphics card.**
Why: on laptops with two graphics chips the graphics card's decoder could hang
and freeze the app. It uses about as much battery; a 4K video takes most of one
processor core, a Full HD video about a tenth.
Workaround: set `QT_FFMPEG_DECODING_HW_DEVICE_TYPES=vaapi` (or `vdpau`, `cuda`)
before starting the app to use the graphics card again.

**In software graphics mode a video costs more processor time.**
Why: Qt's video output draws only through the graphics card and stays black in
software mode, so the app converts and scales every frame itself: a Full HD video
takes about 20 % of one core more than in OpenGL mode. If
the conversion falls behind, frames are skipped, the sound keeps its pace.
Workaround: choose OpenGL or Vulkan in *Settings ▸ General*.

**Only Linux is fully tested; on macOS only the build and the text search are checked, Windows never.**
Why: development happens on Arch Linux. On a Mac (Apple Silicon, Qt from
Homebrew) the app builds, shows its icon and starts, and the fast text search
behind table search was checked on the hardware, but the other features have
not been checked one by one there.

**The macOS app only runs on a Mac that has Qt installed, and it is not signed.**
Why: the app bundle uses the Qt libraries of the Mac it was built on instead of
carrying its own copy, and macOS may refuse an unsigned app from elsewhere.
Workaround: build it on the Mac that will run it.

**True fullscreen (`F`) has only been tested under KDE/Wayland.**
Workaround: if your window manager behaves differently, `Esc` also leaves it.

**On Wayland the mouse wheel does nothing while you drag a file.**
Why: during a drag the desktop keeps the mouse to itself; the app receives no
wheel events at all (measured: 892 drag events, 0 wheel events).
Workaround: move the pointer to the top or bottom edge to scroll, or drop on the
folder bar that appears at the bottom. On X11 the wheel works.

---

## Optional dependencies

**Without ZLIB there is no DOCX editing, without Tesseract no text recognition
(OCR), without Hunspell no spell checking.**
Why: all three are optional, so the app can be built without them.
Workaround: the app runs normally and says why the feature is off.

---

## Gallery and files

**Scrolling is less smooth when every tile carries a tag or is selected.**
Why: a selected tile draws a tinted overlay, and a tagged tile draws a coloured
dot per tag. With 12,000 tiles a frame takes about 6 ms plain, 10 ms once every
tile is tagged, and 14 ms with a full selection on top. Both cost about the same.
Workaround: the compact tile (options mode off, `Alt+S`) does not show the dots
and is back to about 8 ms. A cheaper way would change how a selection and a tag
look; three attempts were measured and none of them helped.

**"Show all files" really shows everything**, including archives and programs.
Why: anything narrower would hide the `.bak` backups the switch exists for.
Unknown types carry a badge with their extension.

**A new file with an unknown extension stays hidden until "Show all files" is on.**
Why: the gallery decides by extension. Files without one only show up if they are
well-known names such as `LICENSE` or `Makefile`.
Workaround: the status line says so when you create the file. The switch is not
flipped for you - it is your setting.

**Deleting only works where a trash exists.**
Why: without a trash the app refuses rather than deleting a file for good.

**The selection rectangle does not scroll the gallery.**
Why: if the view moved underneath it, the result would depend on how fast you
dragged.
Workaround: scroll first, then drag - or use `Ctrl`+click and `Shift`+click.

**Changing a filter clears the selection** (so does opening another folder).
Why: otherwise `Ctrl+C` or *Delete* could act on files you can no longer see.

**Other programs sometimes receive only a few of the files you copied.**
Why: KDE's clipboard manager (Klipper) cuts long file lists short - measured with
29 files, only 3 arrived. The app hands over the full list.
Workaround: pasting inside the app always brings every file. For other programs,
drag the files instead, or turn Klipper off.

**Folders can be selected, but not dragged or copied.**
Why: dragging a folder into another program is not offered.

**Dropping many files asks about each name collision separately.**
Why: every collision concerns a different file; cancelling skips only that one.

**In the list arrangement, tags and renaming go through the right-click menu.**
Why: a row is too low for the editing strip a tile shows on hover.
Workaround: right-click, or switch back to *Tiles*.

**A bookmark group name cannot contain a slash.**
Why: the slash separates nesting levels ("Personal/Learning").
Workaround: write "C, C++" or make two groups. Bookmark names themselves take any
character.

**To put a bookmark group before another one, drop it on the thin strip above
the row.**
Why: dropping on the row itself puts the group *inside* the other one.

**A bookmark does not follow a folder that was renamed outside the app.**
Why: the app only sees what happens outside it when it looks; it then shows the
bookmark greyed out with a warning triangle rather than guess where the folder went.
Workaround: edit the bookmark's path, or tick the folder again in its group.

**Replacing a file with a copy, or from another drive, needs room for both at the same time.**
Why: the old file is only deleted once the new one is complete, so a failed copy never costs you the old one.
Workaround: delete the old file first.

**If the app is killed or the power fails while files are moved, hidden files named `.mgmove-...` can stay behind.**
Why: nothing is deleted before the move is complete. `...-old-<name>` is a file that was about to be replaced or
removed, `...-part-<name>` an unfinished copy. The app does not clean them up by itself.
If you move between two folders of the *same* drive and that drive has no hard links (exFAT and FAT sticks, some network
shares), a crash can also leave a file in the new folder while its notes are still in the old one. Nothing is lost then,
the two are only apart. A move from one drive to another copies first and is not affected.
Workaround: show hidden files; rename an `old` file you still want, delete the rest. Move notes left behind by hand.

**After a power cut, or a stick pulled out without ejecting it, a move that looked finished may not be complete on the drive.**
Why: the contents are written out before the original is deleted, but the final names on the target drive are not.
Workaround: eject the stick before you pull it out.

**Undoing a move fails if notes, a backup or a file with that name are in the old folder again.**
Why: undo never overwrites anything. The step is kept, and older steps are not undone in its place.
Workaround: move away what is in the way and press `Ctrl+Z` again, or drag the file back; you are then asked what to do.

**A file with unsaved changes in an editor cannot be moved, and its move cannot be undone.**
Why: the editor would write to the old folder afterwards. This also holds while a save, an export or *Make document
searchable* is still running for that file, and for a file that *Replace* would remove.
Workaround: save or close the file, then move it. A file that is fully saved closes by itself.

**A file with unsaved changes in an editor cannot be renamed or deleted either, and neither can its folder.**
Why: the editor would write the file back under its old name. This also holds for its notes, and while a save, an export
or a copy to another drive is running. The status line names the file; when several files are deleted, the others go.
Workaround: save or close the file first. A file that is fully saved closes by itself.

**On Windows, renaming a file in its own title bar reopens it: its undo history ends there.**
Why: Windows does not rename a file that a program holds open, so it is closed and opened again under the new name. Text,
Markdown, PDF, video and audio continue at the same place; Word files, tables, HTML and pictures start at the top. On
Linux and macOS the file stays open and nothing reloads, unless it is still loading at that moment.
Workaround: rename before you start editing.

**A file cannot get a name that leftover notes or a backup still use.**
Why: it would take over notes that belong to another file.
Workaround: turn on *Show all files* and delete the leftover, or choose another name.

**`Ctrl+Z` for several deleted files stops when one of them is no longer in the trash, or when its name is taken.**
Why: undo brings back all of them or none, and it does not skip to an older step.
Workaround: make the name free. If the file is gone from the trash, restore the others from the trash by hand; opening
another folder clears the undo history.

**A folder you have emptied can still hold a `<Folder>.mgstore`.**
Why: when the last file leaves, only the tags of the files that left go with it. Categories and tags you created there
yourself stay, so an inbox folder keeps its setup. Leftovers from versions before this one are not cleaned up either.
Workaround: if you no longer need them, close the folder in the app and delete the file.

**A deleted folder's bookmark only comes back with undo in the same session.**
Why: the removed bookmarks are kept in memory until the folder is restored.

**Single pages for a PDF can be picked in the viewer, not when saving several files
from the gallery.**
Why: each file has different pages; the gallery saves every file completely.

**Saving several files as PDF ignores a text file's own PDF colour.**
Why: that colour belongs to the open text file; the gallery uses black for the
printer-friendly style and the editor theme for "as shown".
Workaround: open the file and save it from the *Document* menu.

**A folder with tens of thousands of files pauses briefly before the first tile.**
Why: the folder is read and sorted once up front, which makes the rest much
faster (12,000 files: 18 ms pause, whole read 161 ms instead of 628 ms).
Below a few thousand files the pause is under 3 ms.

**A folder of very large PNGs loads a little slower than one of JPEGs.**
Why: a PNG has to be decoded at full size before it can be shrunk. The app limits
how many of those run at once, so memory stays low (200 large PNGs: 323 MB
instead of 421 MB).
Workaround: none needed; the second visit comes from the thumbnail cache.

**Most small windows close on a click beside them, and a double click there also
hits what lies behind.**
Why: the first click closes the window, the second lands on the gallery and can
open a file. The settings window is already safe; the others follow area by area.
Workaround: close small windows with their buttons or `Esc`.

---

## Tags and categories

**Tagging in a folder of 20,000 files takes about 10 ms.**
Why: every change re-reads the tags of all rows and filters the gallery again.
That is still below one frame.

**Setting a date changes the file's modification time.**
Why: the date is written into the file so every program sees it. Backup and sync
tools will therefore copy the file again.
*Reset* returns to the **creation date**, not to the previous date - that one is
not stored anywhere.

**Tags and categories belong to a folder, not to the whole library.**
Why: they live in a small file next to the media (`<Folder>.mgstore`), so a
folder keeps them when you move or copy it.
A moved file takes its tag along, unless the target folder already has a tag of
that name.

**Tag undo only reaches back within the open folder.**
Why: each step restores that folder's own tag file. Opening another folder clears
the history. Up to 20 steps are kept.

**With the same folder open in both halves, they share one undo history.**
Why: both write the same folder file. The bar always names the step that would be
taken back.

**Undoing a tag deletion across a huge folder tree may not restore every
subfolder.**
Why: the undo keeps at most 512 folders or 8 MB. Beyond that, the open folder
comes back fully, the subfolders only in part - and the status line says so.

**Tag undo has no keyboard shortcut.**
Why: `Ctrl+Z` in the gallery undoes file operations. A second meaning would make
the key unpredictable.
Workaround: use the bar at the bottom of the tag panel.

**Tags and categories share one undo history.**
Why: many actions change both at once, such as deleting a tag that sits in
categories.

---

## PDF

**A text-to-PDF page made only of very short lines cannot be searched in Chrome or
in this app.**
Why: those viewers mistake a narrow column (under about 30 characters) for
vertical text. The file itself is correct; other PDF readers find the words.

**Form fields are drawn by the app.**
Why: the PDF engine Qt uses cannot draw them.
Text fields, check boxes, radio buttons and lists work; push buttons are shown
but do nothing.

**Tracked changes cover adding and deleting annotations, not editing them.**
Why: tracking every move or colour change would mean storing a copy before each
one.

**Page changes can only be undone while the file is open.**
Why: moving, rotating, removing or inserting pages is written into the PDF
immediately. The temporary copy that makes undo possible is deleted when you
close the file.
Workaround: copy the file first if you want a safety net.

**Typed page text becomes permanent if you also changed pages in the same
session.**
Why: the rebuilt file already contains the typed text. Notes, drawings,
highlights and redactions are not affected.

**Extracting pages from more than eight PDFs at once makes the result larger.**
Why: to save memory, only eight source files are kept open at a time; shared
fonts of the others may be written twice. The result is always correct.

**A scanned page has no text until you make the document searchable.**
Workaround: run *Document ▸ Make document searchable* once. It writes the
recognised words into the file.

**Opening another file in the same tile, or closing the tile, stops *Make document searchable*.**
Why: the result belongs to the document it was started for. That file stays as it was. The same holds if the app sees
that the file was changed, renamed or replaced meanwhile; it then says `changed`.
Workaround: wait for the message that it is done, or start it again.

**While *Make document searchable* runs, do not change the same file with another program.**
Why: the app compares only size and times before it writes the result. A change that keeps the size and puts the old
time back goes unnoticed and is overwritten, and so is a change in the last moment. If the file is moved away, another
one takes its name and the first one comes back during the run, it can end up with the other one's content.
Workaround: wait for the message that it is done.

**Pages of a PDF cannot be changed while an old backup lies next to it.**
Why: after a crash or a failed write, `<name>.pdf.mgorig` holds the pages from before the change; `.mgpages.pdf` and
`.mgorig.mgedit` hold inserted pages, notes and text. The app cannot know which state you want, so it changes none of
these files. Notes and text edits still work. It also says so for a PDF whose pages are just being changed in another
tile.
Workaround: move these files away to keep the PDF as it is. To get the other state back, copy `<name>.pdf.mgorig` to
`new.pdf`, `<name>.pdf.mgorig.mgedit` to `new.pdf.mgedit` and `<name>.pdf.mgpages.pdf` to `new.pdf.mgpages.pdf`, then
open `new.pdf`.

**Notes made after the disk became full can still be lost.**
Why: when the PDF is closed, there is no room for them either. The PDF and its backup stay, and the app says so.
Workaround: free some space before you close the PDF.

**Making a document searchable writes the file anew.**
Why: the result replaces the original in one step. Special permissions and tags your file manager stores with the file
(KDE) are lost, a symbolic link becomes a normal file. With a very long file name (about 210 letters or more) it
fails; the original stays as it was.
Workaround: run it on a copy if these matter to you.

**Making a document searchable takes about one second per page.**
Why: text recognition is slow, and running pages in parallel was hardly faster
(+10 %) but nearly doubled memory. It shows progress; closing the file cancels it.

**The recognised text layer holds Latin script only.**
Why: Arabic, Japanese or Cyrillic would need a special embedded font. Such words
are skipped - the app says how many - rather than written wrongly.

**Recognition mistakes become part of the file.**
Why: that is true of every OCR PDF. A misread word is what the search finds.

**On a scanned page, blacking out cannot remove words** - there are only pixels.
Workaround: export as an image, so the covered pixels are gone.

**Embedded audio, video and web links are not found in some PDFs.**
Why: the app reads them straight from the file. Files that store their parts
compressed (common since PDF 1.5) or encrypted hide them; page display, text and
search are not affected.

**The text tool fits notes into the page only on unchanged, unrotated pages.**
Why: it reads the page's own text and lines from the file. On inserted, imported
or rotated pages, on encrypted files and on pages whose fonts lack width
information, the note snaps to the nearest text line as before.

**A frame drag selects notes on one page only.**
Why: the frame stays inside the page where it started. Notes on the next page
can be added with `Ctrl`+click or a second `Ctrl`+drag.

**Dragging one of several selected notes moves only that note.**
Why: moving a group is not built yet. Cut and paste at the pointer moves the
whole group.

**Undo brings deleted notes back, but not their selection.**
Workaround: select them again with a frame.

**Selecting text on a page rotated by 90 or 180 degrees loses the last
character.**
Why: a bug in Qt 6.11; the text itself is correct.
Workaround: drag a little past the word.

---

## Audio player

**A track change is gapless only when the next track is known in advance.**
Why: the next track is prepared while the current one plays. At the end of the
queue, and when *shuffle + repeat all* starts a new round, there is a short pause
(about 0.8 s).

**Your own track order cannot be changed while shuffle is on.**
Why: shuffle replaces your order for as long as it runs. Dragging would write
the current shuffle down as your order, so the grips are hidden instead.
Workaround: switch shuffle off, sort, switch it on again.

**A folder shown with its subfolders keeps no track order.**
Why: the order lives next to the media as `<Folder>.mgal`, and a list made of
several folders has no single place to put it. The order you drag there applies
to the current session only.

**Title and artist are read, never written.**
Why: one wrong byte would damage the file.
Workaround: use a tag editor; the app picks up the change.

**WMA files show their file name instead of the title.**
Why: their tag format is not supported.

**Noise reduction can make very quiet music slightly quieter.**
Why: anything that stays below about -48 dB is treated as noise - a faint
sustained instrument sounds just like hiss (measured: -1.3 dB on very quiet
music, 0 dB on normal music).
Workaround: lower the strength slider; at 0 the signal passes unchanged.

**Noise reduction needs about 1.4 seconds before it works fully.**
Why: it first has to hear what the noise floor is. The start of a track is left
unprocessed.

**Noise reduction is for light hiss, not heavy restoration.**
Why: it lowers broad noise by about 29 dB and costs almost no CPU. Deeper methods
would add a delay the gapless playback cannot absorb.
Workaround: use a dedicated audio editor for damaged recordings.

**The equalizer works on audio files only, not on videos.**
Why: Qt's video player does not hand out its sound, so audio uses the app's own
playback chain.

**Jumping inside long M4A, OGG, FLAC or WAV files is slow.**
Why: for these formats the decoder still starts from the beginning. MP3, AAC,
AC-3 and most MKV files jump directly (45 minutes into a track: 21 ms instead of
2.8 s).
Unnoticeable for songs; noticeable in an hours-long audiobook.

**There is one playback for the whole app.**
Why: starting a second track replaces the first, and changing the folder of the
playing half ends the queue.

**Saving a video's sound works for MP4/MOV and MKV/WEBM - not for AVI or WMV.**
Why: the sound is copied byte for byte, which needs a reader for each container.
AVI and WMV are not planned. Their sound still plays in player mode.

**AAC from MKV/WEBM is saved as `.aac`, not `.m4a`.**
Why: it is the simplest valid form; every player opens it and the sound is
identical to the source.

**A raw sound file (`.ac3`, `.eac3`, `.mp3`, `.aac`) starts a few milliseconds
earlier than the video.**
Why: such files have no timestamps. The offset is at most 23 ms - inaudible.

**A 5.1 track stays 5.1.**
Why: the sound is copied, not converted. The player mixes it down for listening,
but the file keeps all channels.

**For Vorbis, the shown duration can be off by a fraction of a second.**
Why: the exact value would need every packet to be examined. The sound is
identical.

**After a jump, a saved Opus or Vorbis file lands up to 18 ms away from the
video.**
Why: the containers store timing differently. From that point on, the sound is
identical.

**A streaming MP4 with missing parts cannot be saved.**
Why: the file announces sound that is not there - usually an incomplete download.
The message says so.

**DTS, ALAC and raw PCM tracks cannot be saved.**
Why: they would need a container this app does not write.

**The saved sound keeps the video's format.**
Why: nothing is re-encoded - no quality loss. Converting to MP3 or FLAC is not
planned.

**A strongly boosted equalizer plays loud passages quieter.**
Why: boosting cannot create headroom. *Prevent clipping* lowers only the parts
that would distort (loud passages about -6.6 dB, quiet ones -3.3 dB).
Workaround: turn up the volume, or switch *Prevent clipping* off in
*Settings ▸ Audio* and accept the distortion.

**Older equalizer presets sound slightly tamer.**
Why: neighbouring bands do not amplify each other (three bands at +12 dB peak at
12.7 dB, not 17). That is what removes most distortion, and presets made by older
versions were tuned against the stronger sum.
Workaround: adjust the bands and save the preset again.

---

## Two-pane mode

**At most four open files** (two per half when the window is split).
Why: beyond that the tiles are too small to work with.

**In true fullscreen a tile cannot be rearranged.**
Why: the header you would drag is hidden.
Workaround: press `F` or `Esc` first.

---

## Editors

**Notes cannot be read by an older version of the app any more.**
Why: the side file next to a document (`<name>.mgedit`) holds the app's own
compact format, which saves three to four times faster than text. Older files
still open and are rewritten in the compact form the first time they are opened -
after that an older version cannot read them, even for documents you never edited.
Workaround: keep a copy of your side files before going back to an older version.

**The editor cannot tell you whether a function, a class or an include exists.**
Why: that needs a compiler front end - a preprocessor, resolved include paths
and the project's build flags. The editor reads the open file and nothing else,
so it reports only what can be proven wrong from that file alone. A tool that
guessed would put red marks under correct code.

**In a large file the overview's space follows its button only with the next file.**
Why: the text keeps a strip free for the overview, and changing that strip lays
out the whole file again (seconds on 20,000 lines). Files up to about 30,000
characters follow the button at once; a larger one keeps the strip it was opened
with, so after switching the overview on there it covers the right edge, after
switching it off an empty strip stays, until the next file opens in that pane.
Workaround: set the default in *Settings ▸ Editor*; files open with it.

**Fast scrolling in the text editor is not perfectly even with OpenGL or Vulkan.**
Why: Qt's text field redraws all visible lines at once whenever the view leaves
the prepared text, about every quarter screen. That one frame takes 8 ms instead
of 1 ms on a 1920-pixel screen, so with a fast wheel the steps vary by up to a
factor of two although every frame arrives on time. In the power-saver profile
such a frame takes about 20 ms and a fast wheel reaches 82-87 frames per second
with OpenGL and 58 with Vulkan on a 144 Hz screen.
Workaround: the software renderer scrolls more evenly.

**Dragging the divider past large raw text can skip a frame now and then.**
Why: with a large file open as raw text in each half, the software renderer
needs 14-18 ms per step to re-wrap and draw the visible lines on a 1920-pixel
screen, close to a whole frame at 60 Hz. Up to 6 of 40 steps get no picture of
their own; the very first movement of a drag also prepares the letter shapes
once (about 20 ms). The picture always shows the newest wrap, and no pause
follows the drag.
On a 144 Hz laptop panel at 125 % two such files follow the divider at 55-64
frames per second on every backend (27-30 with OpenGL and Vulkan in the
power-saver profile).
Not tried yet: Windows and macOS.

**With a PDF beside the gallery, the divider can show fewer frames in software graphics mode.**
Why: the divider and both halves are now drawn in the same frame, and page and
tiles together sometimes need longer than one refresh of a 144 Hz screen. With a
slow mouse on the *Balanced* power profile the rate went from about 130 to
107-118 frames per second; faster movement, *Performance*, OpenGL and Vulkan are
not affected.
Workaround: choose OpenGL or Vulkan in *Settings ▸ General*.

**Structural checking stops at 4 MB.**
Why: the pass runs in the window's own thread, and checking a very large file on
every pause in typing would stutter. Above that size nothing is underlined.

**Code inside `#if 0` can produce one wrong report.**
Why: brackets in alternative preprocessor branches are followed (`#ifdef` /
`#else` / `#endif` are handled), but a block switched off with `#if 0` that
leaves a bracket open is still counted.
Workaround: switch the check off in *Settings ▸ Editor*.

**A raw string whose content contains `)` plus the same number of characters
plus a quote ends too early.**
Why: the colouring keeps one number per line, and the delimiter of `R"CPP( … )CPP"`
does not fit in it - only its length does. The `LR"` and `u8R"` forms are not
recognised at all.

**A text file over 8 MB opens read-only.**
Why: only the first 8 MB are loaded, so a large log does not freeze the window.
Saving would cut off the rest of the file, so it is blocked; the status bar says
why.
Workaround: use another editor for such files.

**Typing gets slower in files with hundreds of thousands of lines.**
Why: Qt re-arranges the whole document on each keystroke (41 ms at 240,000
lines). The syntax colouring is not the cause.

**The DOCX margin rulers move the page margins, not the paper.**
Why: that is what a margin is, in Word too. A narrower text column usually means
more pages.

**Scrolling while holding a ruler handle changes the margin.**
Why: an A4 page is taller than the window; this is how you reach the bottom
margin. The distance you scroll is added to the margin.
Workaround: let go, scroll, and grab the handle again.

**Dragging a ruler changes the document.**
Why: margins are stored in the document - the only place Word reads them from.
`Ctrl+Z` takes a drag back, the reset button restores 2.5 cm.

**A tab becomes a space in the text of an exported PDF.**
Why: Qt writes spaces into PDFs in a way that reads back as tabs. The app corrects
this, and real tabs turn into spaces along with it.

**A PDF from another Qt program may be read back with split words.**
Why: Chrome and this app then read "Hallo" as "H allo". Files written by this app
are repaired; foreign files are left untouched.
Workaround: Okular or Evince read such files correctly.

**The page number in the text, Markdown and table PDF export is fixed** (centred,
"1/3").
Why: only the DOCX export offers a choice.

**The *As shown* PDF export always prints the background of the view.**
Why: its colours only work on that background. A dark theme therefore costs a lot
of toner.
Workaround: use *Printer-friendly* (the default) for printing.

**An `#if` branch that cuts through a function cannot be folded.**
Why: a branch that opens a function's brace ends before that function does, and
folding one would hide half of the other. The function itself still folds.
Workaround: fold the function, or the whole block around both.

**The text-to-PDF export has no line numbers and ignores folding.**
Why: a folded block in the PDF would mean text missing without notice. The full
text is always exported.

**The DOCX editor only changes what you edit.**
Why: parts of the file it does not understand are kept unchanged - but they
cannot be edited either.

**Dragging a margin ruler stutters in long documents.**
Why: every mouse movement reflows the whole document (about 70 ms at 4,000
paragraphs).
Workaround: drag in short steps.

**A very long DOCX keeps its whole layout in memory.**
Why: page breaks are only known if every paragraph is measured (648 pages: about
166 MB). Typing stays fast.

**A very large photo is loaded at screen size, not at full size.**
Why: a 27-megapixel photo needs 108 MB, yet the window shows only a fraction of
it (one open photo: 157 MB instead of 250 MB). At 100 % zoom the full image is
loaded. PNGs open about 30 % slower this way; JPEGs faster.

**Files written by the app have not been checked in Word itself.**
Why: so far they have only been read back with the app's own reader.

**A search pattern never reaches across a line break.**
Why: search runs line by line (paragraph by paragraph in DOCX), as in most
editors. `.*` stops at the end of the line.

**Replacing inserts the text literally - `\1` is not supported.**
Why: every search is also a literal search, where `\1` has no meaning.

**A badly written pattern can freeze the editor for a moment.**
Why: patterns such as `(a+)+$` can take extremely long on a long line; Qt sets no
time limit.

**In a PDF, a pattern search stops after 500 hits per page.**
Why: a pattern like `.` would match every character. Plain-text search has no
limit.

---

## HTML files

**CSS animations, transitions and blurred backgrounds (`backdrop-filter`) are not shown.**
Why: the app's own renderer draws each page once as a still picture, without a browser engine. A page shows its
final state; an element that only becomes visible through an animation stays as the style sheet leaves it.

**Sticky and fixed headers always lie above the rest of the page.**
Why: they are drawn as their own layer so that scrolling only moves them; a `z-index` that puts page content above
such a header is not followed.

**PDF export: see-through boxes are faded piece by piece.**
Why: Qt's PDF writer has no transparency groups. Drawing the box as an image would
turn its text into a picture that can no longer be selected or searched, so where
parts of a faded box overlap (text on its background), the lower part shows through.
On screen the box is faded as a whole. A faded inline piece of text (`<span>`) is faded run by run on screen too,
so where its own background and text overlap, the background shows through.

**A piece of inline text (`<span>`) set to `vertical-align: top` or `bottom` stays on the baseline.**
Why: such a span would have to be placed after its line is finished, together with everything inside it. Images and
inline-blocks with top or bottom are placed like in a browser; tables align their cells on their own.

**Outlines on inline text (a link, a `<span>`) are not drawn.**
Why: an inline outline would have to follow every line the text wraps onto; outlines on boxes and inline-blocks are
drawn like in a browser.

---

## Markdown files

**Very large Markdown files take a moment to appear, and resizing them pauses the window.**
Why: the whole document has to be laid out before the text view can show it. That now happens in the background, so the window stays responsive while a 750 KB file takes about a second to appear. Making the view narrower than the text lays the file out again in the foreground, about 0.4 s for that file at every step.

**Very large Markdown files use memory while open, and some stays after closing.**
Why: Qt keeps shaping data for every laid-out paragraph while the file is open, and the graphics layer keeps its buffers for reuse. A 750 KB file needs about 50 MB while open and about 70 MB after scrolling through part of it; after closing, about 40 MB stay until the app is closed. Opening it again does not add more.

**Formulas know the common part of TeX, not all of LaTeX.**
Why: they are set by the app's own TeX typesetter (no browser, no KaTeX).
Fractions, roots, sub- and superscripts, sums and integrals with limits,
Greek letters and about 200 symbols, growing brackets, matrices, `cases` and
`aligned`, accents and `\text` work; own macros (`\newcommand`), equation
numbers (`\tag`), colours (`\color` is ignored), `\substack` and other
packages do not. An unknown command is shown as its name in plain text, the
rest of the formula is still drawn. `$` counts as a formula only when the next
`$` closes it with no space inside the edges and no digit after it, so
`$5 and $10` stays text; a literal dollar inside a formula is `\$`. With no
maths font installed (one of STIX Two Math, Latin Modern Math, Cambria Math,
Noto Sans Math and a few others) letters are set in the text font's italics. While the split-screen
divider moves, a paragraph that contains a formula keeps its old line breaks
and re-wraps when the divider stops. Copying the text of a formula from the
exported PDF gives maths letters (𝑎, 𝑏), not plain ones.

**Quotes appear as a shaded box, not with a bar on the left.**
Why: the text view the app uses cannot draw a single edge of a box, and a box
with a border makes it crash. For the same reason table headers are bold but
not shaded, and rows have no alternating colour.

**Of Mermaid only flowcharts, sequence, state, git and mindmap diagrams are drawn.** A `<progress>` bar is a tinted strip at text height, not a rounded control.
Why: each Mermaid diagram type needs its own renderer; so far
only flowcharts (`flowchart` / `graph`), sequence diagrams
(`sequenceDiagram`), state diagrams (`stateDiagram`), git graphs (`gitGraph`)
and mindmaps (`mindmap`) have one. Other diagrams (class, Gantt, pie, …) and diagrams with a mistake appear as a code block.
Styling lines (`classDef`, `style`, `class`, `linkStyle`) and clickable nodes
are ignored; a subgraph's own `direction` is ignored too. In sequence diagrams
participant groups (`box`), `create`/`destroy` and participant types
(`participant A@{…}`) make the diagram a code block; the colour of a
`rect rgb(…)` area is replaced by the editor's accent tint, and message texts
wrap at about 200 px instead of staying on one line. In state diagrams a note
sits before or after its state in the flow instead of beside it, concurrent
regions (`--`) are not separated by a dashed line, and an arrow label can lie
across another arrow in densely connected diagrams. Git graph commits without an
`id:` have no label (Mermaid shows a random hash there), the theme and branch
colours of the `%%{init}%%` or front-matter configuration are not used, and a
`msg:` is not shown. Mindmap icons (`::icon(…)`) and classes are ignored, and
the map grows to two sides instead of Mermaid's free radial arrangement. A diagram with more than
2,000 boxes or participants or 4,000 arrows or messages stays a code block.

**A wide Mermaid diagram shows only a part, and its first appearance takes a moment.**
Why: a diagram wider than the text shrinks to at most three quarters of its size
so its labels stay readable; the rest is reached by dragging it or by zooming out
with `Ctrl+wheel`. Zooming in widens the diagram's frame to the panel, grows it up to
640 pixels high and moves the text below it; the zoom is forgotten when another file opens. The picture
is drawn when it first scrolls into view (about 10 ms once) and kept, about
4 MB for a full-width diagram, until the file is closed; each zoom or
drag step draws it again. While the
divider is dragged, the diagram keeps its old picture, stretched, and is redrawn
sharp a moment after the drag stops. In a PDF a diagram taller than a page is
shrunk to fit one page and starts on a new page.

**A selection that crosses a quote, a folded hint or a table takes all of it.**
Code blocks are not affected. Starting inside a quote and dragging out of it selects the whole quote, because the text engine treats these boxes as one unit.

**Selected text next to sub- or superscript keeps its colour.**
In a paragraph that contains sub- or superscript (also footnote marks), a selection shows its background as usual, but links and code inside it keep their colour instead of switching to the selection's text colour.
Why: the app shifts sub- and superscript itself, and the text layer it draws with would otherwise paint the selected characters a second time at the baseline.

**After dragging the divider or the window edge, text and boxes can shift by one screen pixel.**
On displays with a scale such as 125 % or 150 %, the finished layout sits a fraction of a
pixel away from the preview shown while dragging, and each part is put on whole screen pixels.
It happens once when you let go, not while scrolling; at 100 % nothing moves. In files more
than a million pixels tall (roughly 40,000 lines) the lower edge of the copy icon can also be one pixel
higher or lower; clicking it works as usual.

**HTML inside Markdown is only partly understood.**
Why: formatting tags work (bold, italic, code, keys, sub- and superscript, line
breaks, links, images and folded `<details>` hints); other tags appear as they
are written, and HTML tables are not drawn as tables.

**Images from the internet are not shown.**
Why: the app does not go online. The image's description appears instead, as a
link. Local images wider than 1600 pixels are scaled down, and beyond 64 MB of
images per file only the descriptions appear.

**`&thinsp;`, `&ensp;` and `&emsp;` appear as a normal space.**
Why: named characters such as `&copy;` are read by the HTML reader built into
Qt, and it treats these three as ordinary spaces.

**Task list boxes cannot be ticked in the formatted view.**
Workaround: change `[ ]` to `[x]` in the editable text.

**Copied text contains a blank line around code blocks, quotes and tables.**
Why: the spacing around these boxes is an invisible line in the document, and it
is copied with the text.

---

## CSV and TSV files

**A `.txt` only opens as a table if you allow it and it looks like one.**
Why: most `.txt` files are notes or logs. With *Settings ▸ View ▸ Files ▸ Open
.txt as a table too* on, a file still needs the same number of columns on most of
its first 20 lines.
Workaround: rename it to `.csv`.

**Only three date forms are recognised.**
Why: `01.01.2025`, `2025-01-01` and `01/02/2025` work. `1.1.25` or `Jan 3, 2025`
would need a guessed century or language. Whether `03/04/2025` is March or April
is one setting for all tables (*Settings ▸ View ▸ Files*).
If a single cell in a column is not a date, the whole column is sorted as text.

**Formatting belongs to a column, not to a single cell.**
Why: per cell there would be one entry per cell instead of 125 per file, and
every one of them would have to travel along when you sort, filter or insert a
row. Per column nothing has to move.

**Thousands separators are only added to numbers that have decimals.**
Why: a whole number in a table is usually an identifier. Without the rule an
account number `8400` became `8.400` and a document number `201802010` became
`201.802.010`. The price is that a round amount written as `64083` keeps its
plain shape.
Workaround: write the amount with its decimals (`64083,00`).

**Column formatting and widths are lost if you delete the column and save.**
Why: they live next to the file and follow the column number. Undo brings them
back, but only while the file is open.

**`>200` in the filter compares values**, so a cell that literally says `>200` is
not found this way.
Workaround: use `Ctrl+F`, which always searches literally.

**Dragging with the mouse does not select a block.**
Why: a drag over the table scrolls it, and the table cannot have both on the
same button.
Workaround: hold `Shift` and click the far corner, or hold `Shift` and use the
arrow keys.

**A block of more than 500,000 cells is not copied.**
Why: the text is put together while the window waits, and half a million cells
already fill the clipboard with tens of megabytes. The table says so instead of
freezing.
Workaround: copy it in parts, or filter first.

**A single `,` or `.` in a number is read as a decimal separator.**
Why: `1.234` could be one point two or twelve hundred. The German reading was
chosen; `1.234,56` and `1,234.56` are always read correctly.

**Formulas do not move when you insert or delete rows and columns.**
Why: the formula is plain text in the file, and rewriting it behind your back
could quietly change a result. `=A5` still means row 5 afterwards.
Workaround: correct the formula, or insert rows below the ones you refer to.

**A formula only reaches cells in its own table.**
Why: in a file with several tables, `A1` is the first data row of the table the
formula sits in - otherwise the same formula would show different numbers
depending on which tab is open. Reaching past the table gives `#REF!`.

**Inside a formula, `.` is the decimal point and `;` separates arguments.**
Why: a comma has to be both in different places. A comma between digits counts as
a decimal point (`=1,5*2` works); anywhere else it separates. The *result* is
shown with the separator the file itself uses.

**A formula containing `;` is put in quotes when the file uses `;` as its
separator.**
Why: without the quotes the next reader would see two columns instead of one
formula. Spreadsheets do the same; the file stays correct.

**Formulas are recalculated as a whole after every change.**
Why: about 8 ms on a 15 MB table with 100,000 rows. Tables without any formula
are not affected at all.

**Tagging very many files at once takes a moment.**
Why: about 60 ms for 12,000 files. Each file's previous state is kept so one
`Ctrl+Z` takes the whole batch back.

**A file changed by another program while you edit is not saved over.**
Why: saving would destroy the other change.
Workaround: *Save as copy* writes `<name>_edited.<ext>`; *Reload* takes the other
version. Leaving the file saves the copy automatically.

**In a Windows-1252 file, characters that encoding cannot hold are refused.**
Why: converting the whole file for one cell would change it everywhere.
Workaround: remove the character, or leave the file - your changes are then saved
as a UTF-8 copy.

**Inserting or deleting a column rewrites every line in the file's usual style.**
Why: those lines no longer have an original form. Editing a cell changes only
that line.

**Rows and columns can only be added in a table's own tab, not in *All*.**
Why: in the flat view a new row could belong to either of two tables.

**A filtered or sorted table does not rearrange itself while you edit.**
Why: a row jumping away while you type is worse, as in any spreadsheet.
Workaround: set the filter or click the heading again.

**Only one cell can be selected at a time.**
Why: range selection needs a faster way of drawing the table (see
[Not built yet](#not-built-yet)). Pasting a block of cells works.

**After the table saved, switching to the raw file clears the raw editor's undo
history.**
Why: the raw view reloads the changed file.

**A search stops at 200,000 hits.**
Why: a one-letter search in a large file would otherwise use a lot of memory.
Workaround: type more letters.

**Searching a very large table takes a moment.**
Why: 100,000 rows take about 57 ms, so the search runs in the background; the
table stays usable.
Workaround: switching on `Aa` makes it about four times faster.

**Tables are read up to 32 MB.**
Why: that is about 100,000 rows and 82 MB of memory. Larger files show only their
beginning, and the footer says so.

**The separator and header row are detected automatically and cannot be changed.**
Why: manual switches would take up space for a rare case. The footer shows what
was detected.
Workaround: the raw view shows the file as it is.

**Several tables in one file are only split at blank lines.**
Why: a blank line is the only clear sign in the file; anything else would be a
guess. The *All* tab always shows the whole file.

**A single-field line at the top of a block is taken as the table's title.**
Why: that is how such exports are laid out, and text-only tables can be
recognised no other way.
Workaround: the *All* tab shows every row as data.

**In a table PDF, very long cells are cut off with `…`.**
Why: a column is at most about 320 pixels wide unless you set its width, so that
one long entry does not push every other column onto the next page.
Workaround: drag the column's edge in the table; the PDF uses that width.

**A table PDF uses black text for all columns in the printer-friendly style.**
Why: coloured text costs ink and is hard to read in grey. Column backgrounds stay
as light greys, bold stays bold.

---

## DATEV files

**Search only covers the columns that are shown.**
Why: a hit in a hidden column could not be displayed. Hidden columns are empty
anyway.
Workaround: switch on *all columns*; the search runs again.

**Most header fields are shown by number ("Dateikopf 7") instead of by name.**
Why: DATEV's official field list could not be retrieved, and names from memory
would be unreliable. All values are visible.

**Showing all 125 columns of a DATEV batch freezes the window briefly** (about
0.1 s).
Why: every visible cell is its own element. A faster way of drawing the table is
not built yet.

**Batches larger than 32 MB are cut off.**
Why: that is about 100,000 bookings. The totals then cover only what was read.
Workaround: split the batch.

**DATEV files cannot be edited or exported.**
Why: one wrong field in a bookkeeping file does real damage. This will not
change.

**Only files beginning with `"EXTF";` or `"DTVF";` are shown as a DATEV batch.**
Why: otherwise ordinary CSV files would be mistaken for bookkeeping data. DATEV's
free-form *individual ASCII format* opens as plain text.

**A field like `" "Normalabschr. immater. VermG" "` keeps its inner quotes.**
Why: the file is ambiguous at that point; keeping the quotes loses nothing.
Workaround: the raw view shows the line exactly as written.

---

**Opening the tag or category panel in a very large folder takes a moment.**
Why: the panel builds a chip for every tag and a row for every category, piece by
piece across frames - with 12,000 files and 400 tags the longest stall is about
80 milliseconds. Closing it costs about 160 milliseconds, because dropping the
items cannot be spread out.

**A page of a PDF stays blank for a moment while it is being drawn.**
Why: pages are drawn one at a time in the background. Until one is ready, its
place shows the small preview and the document's own background colour instead
of white, so fast scrolling stays readable.

---

## Not built yet

Planned work, not limits. Once something is built, it moves to
[FEATURES.md](FEATURES.md).

- **Spell checking for Japanese** - Japanese has no spaces between words, so it
  would need a different engine (such as MeCab) plus its own dictionary.
  Arabic only needs the `hunspell-ar` dictionary installed.
- **More syntax languages** - 28 are covered; each new one is a table entry.
- **Writing title, artist, album and cover** into audio and video files - planned.
  It will only be offered for formats where it can be done safely, because one
  wrong byte damages a file.
- **Naming what does not exist** - "this function is unknown", "this include is
  not found". Every editor that does this runs a separate language server
  (clangd, pyright and the like) that has to be installed, needs the project's
  build flags, and uses several hundred megabytes. MediaGallery opens files, not
  projects, so on a single file such a tool would mostly report errors that are
  not there.
- **Charts from table data** - bars, lines, pies and graphs. Nothing of it is
  designed yet.
- **Search in the formatted Markdown view** - the editable text has it (`Ctrl+F`).
- **Desktop integration for Windows and macOS** - an installer that brings the
  needed Qt files along, a Start menu entry and *Open with*. On Linux this exists
  (see the README); on macOS the app has its icon and *Open With*, but still needs the
  Qt of the Mac it was built on; on Windows `cmake --install` copies only the
  program, which does not run there on its own.
- **PDF of DATEV booking batches** - normal CSV and TSV tables can be saved as PDF,
  the booking view not yet.
- **Own drawing for the formatted Markdown view** - would bring quote bars, shaded
  table headers and no pause on very large files. Planned, not decided: typical
  files would barely get faster.
