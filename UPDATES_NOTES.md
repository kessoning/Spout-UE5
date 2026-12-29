# Update Notes

Hey! These are my casual, plain-English notes on what I've been changing in the Spout UE5 plugin. No jargon, no scary technical wall of text. Just me jotting down what got better, what got fixed, and what I've been tinkering with. If you want the nitty-gritty engineering details, those live in the `CHANGELOG.md`. This is the friendly version.

---

## DECEMBER 2026 UPDATES

Version 2.0 is out! It started as a small 1.2 and just kept growing. It's a free download on GitHub for Unreal 5.3 to 5.9,
and the Fab version follows as soon as Fab has checked it. Before this I put out two test builds, called release
candidates, and the final version is the second one with nothing changed under the hood. A lot of it is about how the
picture looks once it leaves Unreal.

If you're on Unreal 5.9 and my older download kept asking you to rebuild the plugin: that was my mistake, not yours. I had
made it before the final Unreal 5.9 came out, so the two didn't match. The 2.0 download is made for the real thing.

The second test build exists because someone tried the first with a lot of cameras at once and their game started to
stutter. That was a really useful report. It turned out every camera was tapping the graphics card on the shoulder
separately, and with ten of them the game kept getting interrupted. Now they all go together, once per frame. In my
test scene, ten cameras went from about 50 to a steady 60 frames per second. The pictures are the same and you don't
have to change anything in your project. If your scene is already too heavy for your graphics card, this won't fix
that part, and with a very busy card the other app can still miss a picture here and there.

The thing people asked about most: other apps showing your Unreal stream as see-through, or not at all. Unreal leaves
the "transparency" part of the picture empty, and a lot of apps take that literally. Senders now have an Alpha
setting, and a Spout Sender you place from now on makes the picture solid by default. The ones already in your levels
stay exactly as they were, and so do your Blueprints, so nothing changes under your feet.

There's a new Output section on the Spout Sender with a few more knobs. You can send 8-bit, which is the format every
app understands (some, like OBS, reportedly only take 8-bit), or high-precision 16-bit. You can ask for the colours
Unreal shows on screen, so a high-quality render target no longer looks too dark in TouchDesigner or Resolume. You can
also shrink or resize the picture, flip it upside down for apps that want it that way, and cap how many frames per
second go out, which saves work when the other app doesn't need every frame. Leave everything as it is and the sender
works exactly like before, with no extra cost. Blueprint users get the same options in a new "Spout Sender With
Options" node.

My favourite new bit: camera senders. Set a Spout Sender to send from a camera, or add a "Spout Camera Sender" to a
Cine Camera, and that camera's view goes out over Spout. It follows the camera's lens, zoom, focus and look settings,
at whatever size you pick, and you can choose which objects it sees. Fair warning: it draws your scene a second time,
so it costs about as much as a second screen would. The frame cap helps here too.

Senders can also be paused now: the stream stays up and the other app keeps showing the last picture, instead of
losing the connection. And on the receiving side, Unreal can ignore or flip the transparency of what it receives.
The faster receive mode also works now with high-precision streams, like another Unreal's viewport, where before
those quietly fell back to the slower mode.

Two things for people who build bigger setups. A sender can now send a little piece of text along with every frame,
like a frame number, a cue name or a camera position, and the app on the other end reads it with the matching frame.
It's the same mechanism the official Spout tools use, so it works both ways with other Spout apps too. And a sender can
tap the receiver on the shoulder each time a new frame is ready, so a receiver that listens for it picks the frame up
right away instead of checking now and then. Both are off unless you turn them on.

Camera senders can use that text too. Turn on "Publish Camera Data" and every frame carries where the camera was,
which way it pointed, its zoom, and the frame number and timecode. Another Unreal project reads it with a single node,
so it can line up its own camera, a projection or an overlay with the picture. Other apps get the same values as a
small, readable block of text.

Spout now also plugs into Unreal's own video tools. Make a "Spout Media Source", type in a sender's name, and a
regular Media Player shows that stream like a video, on a Media Texture you can use in any material or widget. It goes
the other way too: a "Spout Media Output" lets Unreal's Media Capture send a viewport or a render target out over Spout,
with the same output settings as the senders. If you already work with Media Players and Media Capture, Spout now fits
right in. You can even skip the asset: ask a Media Player to open spout:// followed by the sender's name, and it plays
that stream with the usual settings. If you just need a texture in a material, the receiver actor is still the lighter
way to go. To make this work, turning on Spout now also turns on two plugins that come with Unreal (Media IO
Framework and OpenColorIO), so don't be surprised to see them switched on.

I also cleaned out an old fallback mode from the very early days that nobody should need anymore, along with a pile of
hidden test switches. If you never touched the console settings, nothing changes for you. An experiment I'd added
to make the older receive mode wait a moment for each new frame is gone as well: it never got reliable enough, and the
frame tap above does the job properly. A few old Blueprint nodes for listing senders still work, but Unreal now
suggests their newer replacements when you compile.

A small one that bugged me: the Spout actors had a chunky black square as their icon in the Outliner. They now get a
clean white Spout logo that blends in with Unreal's own icons, and the new camera sender gets it too.

Another small one: if your Blueprint closed a receiver after Unreal had already closed it at the end of Play, the log
showed a warning that made it sound like you'd done something wrong. Now it just says the receiver was already closed.

I tidied up the plugin's own folder as well. The examples now live in an Examples folder and the materials the
plugin uses in a Materials folder, instead of everything sitting in one folder called Content. A few examples also lost
their odd names, like the sender example that ended in an underscore. Your projects keep finding them, so levels and
Blueprints you saved with an older version open just like before. Save them once and they'll remember the new spots.
While I was in there I noticed the receiver example's note in its Blueprint only said "Comment", which wasn't much
help. It now explains what the example does and how to point it at your own stream.

I also went looking for hiccups. Every time a stream started, the plugin had to ask Windows about every display mode
your screen supports, which took several milliseconds right in the middle of a frame, once for the sender and once
for the receiver. It now does that ahead of time in the background, so starting a handful of streams no longer gives
you a little stutter. While I was in there I found that turning frame counting on or off in the SpoutSettings app
could be ignored until you restarted Unreal, if you had closed a stream earlier in the session. Now it applies to the
next stream you open.

The documentation website got a full refresh too. It was still describing the very first version, so it now covers
everything up to 2.0: the drag-and-drop actors, the camera sender, the new output settings, streaming while you edit
the level, and an up-to-date troubleshooting list.

I tested all of this on my laptop with Unreal 5.6 to 5.9 first, and now that I have 5.3, 5.4 and 5.5 installed again,
on those too. Then, before the first test build, I ran my full set of release checks on every version from
5.3 to 5.9: building it, installing it the way Fab does, opening real test projects, packaging games and running
them, and opening a project saved with 1.1.0 to make sure upgrading doesn't break anything. Those checks caught a
couple of things I'd missed, and they're fixed now. So it works on every version from 5.3 to 5.9, same as before.

I also timed 2.0 against 1.1.0, side by side, on the same laptop. Nothing got slower, the picture arrives just as
quickly, and memory use is the same. I left two long runs going for half an hour each, one with four streams at
once and one that keeps closing and reopening a stream every two seconds, and both stayed smooth with steady memory
the whole time. One test looked a tiny bit slower at first, so I ran it eight more times, and 2.0 actually came out
slightly ahead.

One heads-up if you build C++ projects on Unreal 5.3 or 5.4: recent versions of Visual Studio can't compile those
two engine versions at all, with or without Spout. The fix is to install a slightly older compiler next to it, and
the troubleshooting page now walks you through it step by step. Unreal 5.5 and later are fine.

---

## NOVEMBER 2026 UPDATES

This is the big one: the plugin's first proper release, version 1.0.0, is out. It's a free download on GitHub for
Unreal 5.3 to 5.8, and it's coming to Fab for the same versions once their review is done. Besides everything I tested over the last months, I added two things before letting it go.

First, a sender option called **Game Viewport Only**. If you sent the game view while playing inside the Unreal editor,
the other app used to get the whole editor window, toolbars, panels and all. Now it can get just the game, and
whatever you draw on top of it (HUD, UMG widgets) comes along. It's the new default. One thing to watch if you used an
earlier build: a Spout Sender node set to the old "Game Viewport" option switches to the new one when you open your
Blueprint, even if you picked it on purpose, because Unreal can't tell a choice from a setting you never touched. If
you want the whole editor window, pick "Game Viewport (Whole Window)" again and save. The editor's thin blue line along
the top of the active viewport ends up in the picture too, a one-pixel strip, but I'd rather tell you.

Second, you don't need a Blueprint at all anymore. There's a new Spout category in the Place Actors panel (if your
panel is short, look under More, or search for "Spout"). Drag in a Spout Sender and press Play, and your game goes out
to other apps. Drag in a Spout Receiver and it shows what another app sends, on its own little screen in the level,
already the right shape. Leave its name empty and it picks a sender from another app and sticks with it, waiting if
that app stops. Every setting is in the Details panel with a short explanation, plus a status line that says what's
going on while you play.

Several receivers, and your Blueprints, can share the same stream. Removing or switching off one receiver doesn't
interrupt the others. The one exception: a Blueprint that closes the stream with Close Receiver closes it for everyone
(that's how that node has always worked), and the receivers then pick it up again by themselves.

Two honest notes. The receiver's screen sits in your level like any glowing surface, so your level's exposure and tone
mapping still change how it looks a little; for exact colours, use its output render target or check in another app.
And I tested the two new things most on Unreal 5.8, then on every version from 5.3 to 5.8 in a small test game. Getting
them ready for the older versions turned up three real problems (the code didn't build there, the receiver's screen
couldn't load its look, and sending only the game crashed Unreal 5.3). All three are fixed in the files you download.

There's also a proper manual now. Every download comes with a PDF in the plugin's Docs folder that has it all in one
place: how to install it, the drag-and-drop actors, sending and receiving, colours, packaging your game, the known
limits, what to do when something goes wrong, and a full list of every Blueprint node. For the coders among you, it
also explains how to use everything from C++, with ready-to-copy examples. It's made straight from the same pages as
the online docs, so the two always say the same thing.

One small fix after release, found by Fab's review. Their build machine for Unreal 5.3 couldn't compile the plugin. It
has an older copy of Microsoft's Windows developer files than I do, and one of my files ended up picking a graphics
header from that older copy instead of the newer one that comes with Unreal. I changed the order of two lines so the
plugin always uses Unreal's own copy. Nothing changes in how the plugin works. All the downloads, on Fab, GitHub and
Patreon, have been rebuilt with the fix. If you grabbed the plugin earlier this month, it keeps working as it is. You
only need the new download if you compile the plugin yourself from its source.

Mid-month I put out a small follow-up, version 1.0.1. Nothing big changes in how you use the plugin, it's mostly
fixes and housekeeping, but a couple of them are worth knowing about.

The main fix: if you had two Game Viewport Only senders and started the second one a bit later than the first, the
first one quietly stopped sending. Both keep going now. I wrote a test that does exactly that, checked that it caught
the problem on the old code, and it passes with the fix on every Unreal version.

Unreal 5.9 is in. There's a download for it on GitHub next to the 5.3 to 5.8 ones. The only thing 5.9 complained about
was a line in my own test code, not in the plugin itself.

If you receive another Unreal's viewport with Async Receive on (the default), you used to get a yellow warning in the
log, and it even called Async Receive "the prototype", which was a leftover from when I was building it. Async
Receive only takes 8-bit pictures, and an Unreal viewport sends 10-bit ones, so those streams are received the
regular way. That's how it's meant to work, so it's now a quiet information line instead. On the Spout Receiver
actor, Applied Settings now tells you which way it's actually receiving, not just what you asked for.

Behind the scenes: my own test suite no longer gets built into your editor when you use the plugin, so builds of your
project carry a bit less. And I finally tracked down exactly which version of the Spout library the plugin ships
with. It's the official Spout 2.007.017 release, identical down to the last byte. The newest Spout came out in
October, and moving to it is on the list for the next bigger update.

For testing, besides my usual automated checks on every version, I installed the actual downloads into small test
projects for each Unreal version, from 5.3 to 5.9: build, open, play with a sender and two receivers, then make
packaged games and run those too. Everything passed. I also checked something I hadn't before: that the ready-made
files in each download load and work in a project that can't compile anything, which is how most of you use them.

And to close the month, version 1.1.0, the first bigger update since the release. It's all about working in the
editor, and nothing you already built needs to change. Everything new stays off until you switch it on.

The headline: the Spout Sender and Spout Receiver actors can now work while you're building your level, without
pressing Play. Each one has a new checkbox (Send In Editor, Receive In Editor), and there's a new page in Project
Settings, under Plugins > Spout, where you allow it once for the project. In the editor, a sender sends what you see in
your level viewport, so another app can follow along while you move around and build. A receiver shows the other app's
picture right in your level as you work. Press Play and the playing copy takes over, then hands everything back when
you stop. One catch: Unreal only keeps the level moving while the viewport is in Realtime mode. If it isn't, the
actors now tell you they're paused and how to fix it (Ctrl+R in the viewport). A second catch I only found at the very
end: Unreal also stops the viewport by default whenever it's in the background, like while you're looking at OBS. If
your editor stream freezes the moment you click away, open Editor Preferences, go to General > Performance and turn
off "Use Less CPU when in Background".

That same settings page also holds the plugin's limits and a couple of handy defaults, like the name new senders get.
Before, those were console commands only.

Finding senders got easier. There's a new node that lists every sender running on your machine, with its size, its
format and which app it comes from. The receiver actor's dropdown shows the size and format too, so you can tell your
two "Camera" senders apart.

And when a receiver stays black, there's now a node that tells you why, in plain words, with the setting to change.
Two reasons that used to be silent now speak up: when a fifth thing tries to read the same stream in one frame (there's
a limit of four, and the settings page can raise it), and when the other app runs on a different graphics card, which
happens a lot on laptops with two of them. Spout can't share pictures between two graphics cards, so the log now says
which two are involved, once, instead of nagging every few seconds.

The example Blueprints finally talk to each other. Drop the sender and receiver examples into a level, press Play,
and the receiver shows what the sender sends, no setup needed. The receiver example also got a name box so you can
point it at anything else, its picture no longer changes with the lights in your level, and it stopped filling the
log with a warning when it received an Unreal viewport. If you had the old receiver example listening to a sender
called "Spout", type Spout into its new name box.

A few things got lighter under the hood. The very first Spout moment of your game now takes about a quarter less time
(on my machine, from about 48 thousandths of a second to about 35). A big 4K receiver needs a good chunk less of the
plugin's memory allowance. Several senders at once finish their work faster each frame, and senders that share the
game view give their memory back when you stop the last one. I measured each of these against the same build with
the change turned off, on my desktop, and only kept the ones that really helped. Two other ideas didn't make it: one
dropped frames when the graphics card was busy, and the other, which let unused receivers rest, turned out to leave a
receiver that's only checked once a second stuck on an old picture. I caught that one while writing these docs, so
it's out until I get it right.

Ending Play inside the editor now only closes what that Play session opened, so anything the editor itself is
showing keeps going. The bundled Spout library is the newest official release, 2.007.018, and the files from it the
plugin never used are gone from the download.

The full release check is done, and 1.1.0 passed all of it: every test on every Unreal version from 5.3 to 5.9, the
actual downloads installed into test projects, and projects made with 1.0.1 opened to make sure they still work as
they did. As the very last step I raced 1.0.1 and 1.1.0 against each other on my laptop, taking turns, through 18
sending and receiving tests. 1.1.0 wasn't measurably slower in any of them, pictures got to the other side about a
thousandth of a second sooner, and a half-hour run with four streams at once lost 4 pictures out of about 432,000.
One thing I'll be upfront about: in the stress tests that resize or restart a stream over and over, 1.1.0 keeps a bit
more graphics memory around, up to about a quarter of a gigabyte.

One small follow-up right after the release, still as part of 1.1.0. Remember the catch from above, where an editor
stream freezes the moment you click over to another app? The actors now say exactly that. Instead of the hint about
Realtime, which doesn't help in that case, the status line tells you Unreal is in the background and names the
setting to turn off: Editor Preferences, General > Performance, "Use Less CPU when in Background". The stream still
pauses until you change that setting yourself, I'm not going to flip your editor preferences behind your back, but
you no longer have to guess why. The downloads on GitHub are rebuilt with it, so grab yours again if you got it on release day.
They now come for Unreal 5.6 to 5.9. For 5.3 to 5.5 there's no ready-made download of this version anymore, only the
source. I also fixed one line of code that older versions of Visual Studio refused to build. If you just download
the plugin and use it, you'd never have noticed that one.

## OCTOBER 2026 UPDATES

This month is mostly groundwork. Two changes are on for everyone: the new way pictures travel between
Unreal and Spout, and, at the very end of the month, sending without making Unreal wait. Everything
else stays switched off unless you turn it on.

I also did my release testing this month on my gaming laptop, an RTX 2060 machine, because it's
much closer to what a lot of you have. The good news: the standard tests, sending and receiving at
normal and 4K sizes, several streams at once, and starting and stopping, all hold a smooth 60
frames per second there, meet their delivery targets and never showed a damaged picture. I didn't
relax any of the pass marks to get that.

The honest news: in a heavier test scene that already keeps the laptop's graphics card busy, sending a
stream out of Unreal costs real frame rate. That scene ran at about 40 frames per second on its own,
and about 35 while sending. Receiving cost much less, about half a frame per second. If you build heavy scenes on
a laptop, measure with and without your streams. I also found that some sending apps hold on to the
shared picture until their own graphics work is done, and on a busy card that makes Unreal skip a few
frames (it shows the previous one, nothing breaks). Both are written up in the limitations document.
No code changed for any of this, just the documentation.

The big one first. Spout and Unreal speak slightly different graphics dialects, so the plugin has
always needed a go-between to hand pictures from one to the other. Until now that go-between worked
directly on Unreal's own pictures, which tied it closely to what Unreal was doing at the same moment.
Now the plugin keeps its own little set of holding pictures and hands images through those instead,
so it never reaches into Unreal's pictures directly. The pixels you get are the same, colours and
transparency included. Every wait along the way has a short time limit, so a stuck picture can't
freeze things for long: it just gets skipped and the next one goes through. The old go-between is
still there as a fallback setting if you ever need it, and the log tells you which one a session is
using.

While testing the release I also caught a small slowdown in how the plugin cleans up after a rare
hiccup. In those unusual moments it asks the graphics card whether some earlier work is done, and on
my NVIDIA laptop that question could sit unanswered for about three seconds. Now it asks in a way the
graphics card answers right away, about a hundredth of a second in my test. You would only ever
notice this if something had already gone wrong, but it's one less thing to wait on.

I've been chasing the last bit of stutter you can get when Unreal and the other app both run at the
same frame rate. Their timing drifts, and every now and then Unreal asks for the picture a hair
before the other app has finished the next one, so you see the same frame twice and then one gets
skipped. I added a few experimental switches that try to help with exactly that: Unreal can wait a
very short moment for a frame that is about to arrive, and it double-checks what the other app has
published at the moment it actually grabs the picture.

They are all switched off by default, and with them off none of the new waiting or double-checking
runs. I checked that by counting, in a test run, how often the new steps happened: zero. I haven't
done a side-by-side speed comparison with last month's version, so I won't promise it's identical,
only that the new parts stay out of the way. I'm still measuring whether they really help and what
they cost. If you like to experiment, the switches are listed in the limitations document, with
honest notes about what they can and can't do.
They don't make frame delivery perfect and they don't remove delay. Two apps on separate clocks
sharing one picture will always miss a frame now and then.

One safety rail went in with them: that short wait can never be longer than a thousandth of a second
per frame, whatever number you type into the setting. I still have to run this last change through
the full set of tests, so treat it as freshly added.

I also tidied up how the plugin decides that a frame has really arrived. A frame only counts once
the copy has actually finished, and if anything goes wrong on the way (the other app is busy, the
copy fails), the plugin simply tries again on the next frame instead of forgetting about it.

There's a new checkbox too, and it's off unless you tick it: Async Receive (Beta). You'll find it
on the example receiver actor, under Spout and then Experimental, and as an extra option on both
receive nodes. When it's on, the picture is fetched in the background instead of making Unreal's
drawing work wait for it. In my tests under heavy load that meant Unreal waited far less and no
frame from the other app went missing. But it isn't a free speed boost: in the same test the frame
times got a bit spikier and the picture arrived a little later. That's why it says Beta, why it
stays off for everyone who doesn't ask for it, and why I'd only turn it on after trying it in your
own project.

It works per stream name. Everything in your project that receives the same name shares one
connection, so they all have to agree: the first one to connect decides, and anything asking for
the other setting is politely turned away with a message in the log, without disturbing the ones
already running. Different names can use different settings side by side. To switch, close that
receiver and open it again (or just set it before you hit Play). If the background mode can't be
used for a stream, for example because the other app sends a picture format it doesn't support,
the receiver keeps working the normal way, and the log and the stream status tell you which mode is
really running and why.

Later in the month I fixed a safety gap in that Beta mode. When its background copy took unusually
long, or the graphics card failed to confirm it, the receiver let go of the other app's picture
before it was sure it had finished reading it. Nothing broken ever reached your screen, because those
copies were thrown away, but the other app could start drawing into a picture that was still being
read. Now the receiver keeps hold until the copy has really finished, just like the normal receive
mode always has. The trade-off: if the graphics card gets stuck, closing that receiver or stopping
the game waits for it too, and the log says so every few seconds while it waits.

I also chased down why that Beta mode sometimes skipped a frame when both apps ran at the same speed.
I recorded every single frame for five minutes and found the reason: the background helper would
finish fetching a picture a split second after Unreal had asked for one, and then fetch the next
picture just before Unreal asked again, so the first of the two never got shown. Now, when Unreal asks
and a picture is literally being fetched right that moment, it waits for it, but never more than a
thousandth of a second per frame in total. In my tests that took it from missing about 3.4 % of frames
down to between 0.2 % and 2.7 %, and in the matching test the picture arrived just as quickly as
before. It's still not perfect: two
apps on separate clocks can still drop the odd frame. The Beta checkbox is still off unless you turn it
on.

Then I found a hidden hiccup in that same Beta mode. Before fetching a picture, Unreal checks that the
connection is still open, and that little check had to queue behind the background helper whenever
the helper was waiting for the other app. Usually that was nothing, but now and then Unreal's drawing
work stood still for several thousandths of a second, once for 17. Now the check just looks without
queuing. In my tests those stalls went from up to 15 per three-minute run to a single one, and from 79
to 1 with four streams at once, while the pictures arrived just as often and just as fast as before.
The normal receive mode and sending use the same check, so they got it too.

Right at the end of the month I changed how sending works, and this one is on for everyone. Sending a
picture out of Unreal used to make Unreal wait until the copy was done, which on a busy graphics card
cost frame rate. Now a little helper does that waiting in the background. In my laptop test scene
Unreal kept its 60 frames per second while sending, where it used to drop to about 58. The pictures
still go out in order, just a few thousandths of a second later. If another app is holding the
picture when Unreal wants to send, the helper skips that frame and sends the next one instead of
making Unreal wait, and it counts every frame it skips. Each sender uses a bit more memory, one extra
picture's worth.

One thing I couldn't pin down is how much extra work the helper gives the graphics card. One of my
measurements said about a thousandth of a second per frame, and the others were too noisy to call, so
I'm telling you that rather than claiming it's free. I also haven't re-measured the heavy scene from
the start of this month with it. The viewport sender works exactly as before.

And the last big one of the month: receiving in the background is now the normal way to receive. The
checkbox lost its Beta label. It's called Async Receive, it sits right under Spout on the example
receiver actor, and it's ticked unless you untick it. Why the switch? In my long test the old way
kept freezing for a moment, again and again, more than a thousand times in half an hour, when the other
app held on to its picture while finishing its own drawing. The background way got through the same
half hour with just one short freeze (more on that below). I also
compared the two side by side many times. With the background way far fewer frames went missing, the
picture on screen was rarely more than about 20 thousandths of a second old (the old way sometimes
showed one more than 50 thousandths old), and Unreal itself spent far less time waiting. The one thing
that didn't improve: from the moment the other app finishes a picture to the moment Unreal uses it,
the typical time stayed about the same, sometimes a hair slower. These are timings measured inside
the game, not on the screen itself.

The old way is still there. Untick the box, or turn the option off on the receive node, and you get
exactly the receive you had before. One thing to know if you used the Beta checkbox in a test
project: Unreal can't tell a box you never touched from one you unticked on purpose, so a box that
was simply left unticked now follows the new default and turns on. If you want a receiver to stay on
the old way, untick it again and save. Projects made before the checkbox existed just pick up the
new default. And if you had switched the plugin to its slower fallback that copies pictures through
the main processor, that setting still wins: receivers keep using it until you switch it back.

I also tried a few ideas to squeeze out even more frames, like holding on to one extra picture, or
letting the old way try a second time at the end of each frame. Some of them helped a little, but
each one either made the picture arrive later or made things worse with several streams at once, so
none of them made it in. I'd rather show you a fresh picture than a complete one that's late.

One more honest note from the very end of the month. The half-hour test of the version before the
colour fix below didn't pass all of my strict smoothness checks. Overall it showed about 97 of every 100 frames the other app
sent, which is what I ask for. But there were three ten-second stretches where roughly one frame in
ten got skipped, so movement looked a bit choppy, five frames in a row went missing right at the
start, and once the picture stood still for about a twelfth of a second. I went through the recordings
and didn't find a bug in the plugin. It comes down to timing: my test app holds on to its picture
while it finishes its own drawing, sometimes several frames in a row, and now and then Unreal and the
test app fall into step in a way that keeps causing skips for a while. The fixes I know of would
all make the picture arrive later, and I'd rather keep it fresh, so I'm releasing it with this
written up plainly in the limitations document. I've only measured this with my own test app on my
laptop, so I can't tell you yet how it behaves with other programs.

And one fix that came out of testing with the Spout demo receiver. If you sent your game viewport
from one Unreal and received it in another Unreal, the picture came out too bright and washed out,
and no colour setting on the receiving side could fix it. Here's why. Unreal keeps the picture it
shows on screen already prepared for the screen, with the brightness curve baked in, and by default
it keeps it in a slightly finer format than usual. Pictures in that format normally hold plain,
unprepared colours, and Spout has no way to say which kind it's sending. So the receiving Unreal
assumed plain colours and the curve got applied twice. The demo receiver shows the picture exactly
as it arrives, which is why it always looked right there.

Now the sRGB colour setting on the receiving side works for those pictures too. Pick sRGB and the
picture looks the way it did on the sending screen. I checked every shade that format can hold
against the exact maths, and a real game window as well, on both Unreal versions I test, and they
all came out where they should. Transparency comes through untouched. The default setting stays as
it was, because the same format is also used for render targets that really do hold plain colours,
and those already looked right. The plugin can't tell the two apart, so it doesn't guess: you choose.
Nothing changes on the sending side.

A few things to know. A picture received this way takes twice the memory, because it's stored in a
finer format so no shading detail gets lost. If you also copy it into your own render target, that
one needs the RGBA16f format. It works with the normal way of receiving, not the background one, so
a stream like this quietly uses the normal way, and the log tells you so. On my laptop the colour
step took about as long as the plain copy it replaces in the standard setup, and it doesn't hold the
picture back by a frame. HDR is a different story: with HDR output turned on, Unreal's picture uses
a different curve that this setting doesn't handle.

Because this changed the plugin itself, I ran all my release tests again on the new version instead of
reusing the old results, and almost everything passed. That includes sending a real game window from
one packaged game to another and checking the colours against the screen. The half-hour test came out
better than last time, but still not perfect. Overall it showed about 98 of every 100 frames, it never
missed more than two in a row, and the picture never stood still. But there was one ten-second stretch
where roughly one frame in ten got skipped, just under my 90 percent mark, so movement looked a bit
choppy there for those few seconds. It's the same timing effect as before, Unreal and the test app
falling into step, and not the other app holding on to its picture. I decided to release with it and
wrote it up plainly in the limitations document. I didn't loosen any pass mark to get there.

---

## SEPTEMBER 2026 UPDATES

The biggest find from my final hands-on test: pictures sent from Unreal with the normal sRGB colour
setting didn't show up at all in the Spout demo receiver. It just said "No sender detected", even
for the example sender that comes with the plugin. It turns out the Spout demo apps, and other apps
built on the same part of Spout, only accept a fixed list of picture types, and the label I was
putting on Unreal's sRGB pictures wasn't on that list. The plugin now sends them with the plain
label instead, and the picture itself is exactly the same, pixel for pixel. My Unreal outputs now
show up in the Spout demo receiver, and other apps built the same way should accept them too (the
demo receiver is the one I've actually tested so far).

There's one trade-off worth knowing about. The stream used to carry a little tag saying "these
colours are sRGB", and now it doesn't, because that tag is exactly what those apps were refusing.
For most setups nothing changes, since apps already assume that's what they're getting. But if your
render target uses Force Linear Gamma (which is switched on by default in the Create Texture Render
Target 2D node), its colours are stored differently, and the receiving app can no longer tell. So
you have to tell it yourself: in Unreal, set the receiver's Color Space to Linear, or pick the
matching option in the other app. Or just switch Force Linear Gamma off on the sending side.
Unreal to Unreal looks exactly the same as before.

Then my long test run turned up something that looked like random stutter. When Unreal and the
other app both run at 60 frames a second, their timing slowly drifts, and every so often it lines
up so that Unreal keeps asking for the shared picture at the exact moment the other app is busy
writing it. The plugin used to give up instantly when that happened, so it could miss frame after
frame. In my tests the received picture froze for up to about half a second. Now the plugin waits a
tiny moment (2 milliseconds by default) for the other app to finish, and in the same test the worst
hiccup dropped to a couple of frames. If you ever want it to never wait, set r.Spout.AccessWaitMs
to 0. That only switches off the waiting, though: all the other fixes in this update stay on. The
wait can't go above 10 milliseconds, and it only happens when the other app is actually busy with
the picture. One thing to know: the 2 milliseconds is per stream, not per frame. If you have lots
of streams and another app keeps them all locked up, those little waits add up. In my test, an app
that held eight streams at once added about 13 milliseconds of waiting to every frame, which is a
big chunk of a 60 fps frame, and Unreal's frame times went up until the other app let go.

I also rewrote the warning messages that go with this. The log used to say it had "timed out
waiting", which made it sound like the plugin was stuck. The message now says plainly that the
other app still had the picture after the short wait, so the frame was skipped (or, when receiving,
the plugin tries again next time and grabs whatever picture is newest by then), and that the next
one goes through as soon as it's free.

There's one thing the wait can't fix, and I've written it up as a known limitation. The receiver
looks at the incoming stream once per Unreal frame and grabs whatever picture is newest. Spout
doesn't keep a queue, so if the other app swaps in two new pictures between two of Unreal's looks,
one of them is never seen. When both sides run at 60 frames a second, their timing drifts, and
every now and then it lines up almost exactly. During that stretch the odd frame gets skipped and
the one before it shows twice. Nothing freezes and nobody is fighting over the picture, so the wait
setting makes no difference. In my tests, in a 10 second stretch like that about 87 to 89 out of
every 100 frames made it through, while whole runs of a few minutes still got about 99. Running
Unreal faster than the other app makes it rarer, but I can't promise every single frame, because a
hiccup on either side can still drop one.

One more: some apps protect the shared picture with a different kind of lock than the Spout demo
apps use. If one of those holds on to the picture for a long time, Unreal can miss several frames
in a row, wait or no wait. In my test, an app that held the picture for 20 milliseconds on every
tenth frame got about 84 out of 100 frames across, with up to 14 missed in a row. If you use an app
like that, test it with your real setup.

While testing the fix I found one more small bug. If you made a render target with the plugin's
Create Texture Render Target 2D node and drew into it straight away, in that same frame, the
drawing could vanish, because the plugin finished setting the target up a moment later and wiped
it clean. That's fixed now: whatever you draw right after creating it stays there, just like with
Unreal's own render target node.

A correction from my final hands-on test: I used to say the downloads let you package a game
without Visual Studio. That was wrong, and I've fixed the docs. You can install the prebuilt plugin
and open your project in the editor without a compiler, but packaging a game needs Visual Studio
with the C++ tools, and that's the setup I support. One gotcha I hit: with the plugin in the
Plugins folder of a Blueprint-only project, my test game got packaged without the plugin and
complained at startup that it couldn't find it. Adding any C++ class to the project and packaging
again fixed it, so that's the workaround I recommend for now.

While running the final checks, one test launch out of roughly 180 reported broken pictures from the
example receiver. I dug into it, and it was the test being too strict, not the plugin sending bad
pictures. When the incoming picture changes size, the plugin resizes your output picture, and if the
other app happens to be busy at that exact moment, the output shows its plain background colour for
one update before the new picture lands. The test mistook that plain colour for damage. I taught it
to recognise that case, kept it strict about everything else, and added a line to the docs so nobody
is surprised by it.

I'm wrapping up the last checks before my own final hands-on test of the release.
The 1.0.0 version I prepared back in August never actually went out, so everything from this month
is going into 1.0.0 too. I also added a calmer restart test to the release checks: it closes and
reopens a stream every two seconds and has to keep the picture flowing the whole time without
running out of memory budget. The tougher test that restarts twice a second is still in there and
still runs out of budget, because a closed picture keeps its memory booked until Unreal's cleanup
comes around. I'm keeping that result visible rather than hiding it, and the docs now say plainly
that there isn't one safe restart speed that fits every project.

I finally tracked down the restart slowdown. Every time a stream was closed and reopened, the
plugin was setting up a small helper object from the Spout library twice over, and on my machine
each setup quietly took about fifteen milliseconds. That is most of a frame, and rapid restarts
paid it twice. The plugin now keeps those helpers around and reuses them, so a restart costs
about as much as a normal frame. I also left permanent timing markers in the send and receive
paths, so the next time something feels slow I can see exactly which step it is.

One thing this does not change: when you close a receiver, the picture it gave you stays valid
until Unreal cleans it up, and that cleanup runs about once a minute in a packaged game. If you
close and reopen receivers many times a second for a long time, the memory budget still fills up
until that cleanup happens. Keeping the receiver open while a sender restarts avoids it entirely.

I've cleaned up another part of the release checks. They now keep a clearer record of the exact
Unreal build used and double-check the performance measurements before accepting a pass. A short
test or a result with inconsistent numbers can no longer slip through just by saying it succeeded.
If an engine folder points to a different Unreal version than requested, the build now stops early
with a clear explanation instead of producing a package under the wrong version label.
This improves how I verify releases; the remaining restart slowdown still needs its own work.

I've been working through more of the fixes from the big review of the plugin. Streams now have
limits on queued work and retained pictures, and the new status nodes make skipped requests and
busy connections easier to see. Looking for a missing sender no longer leaves unused records behind.

I've also tightened the release checks: they install the actual download archive into a fresh
project, check its documentation links and exercise the included examples. Build tools now stop
cleanly when a process times out, even if it refuses to exit. These changes are still unreleased.

Those checks found two missing connections in the examples. I've connected the sender's picture
source and fixed how the receiver creates its material. Both examples now close their stream when
they leave play, and I've checked their pictures against a separate Spout process.

I've also kept working through the fixes from that review. Several screens can now receive the
same picture reliably, even when a sender is paused or a screen is recreated. Closing an old
receiver also leaves newer material changes alone.

I've added a receiver node that takes a material you create once and reuse. The release checks now
look for changing pictures during performance runs and keep each run's results separate, with a
record of exactly which build produced them. These changes are still unreleased.
I've also added a comparison run with Spout disabled. The new checks caught a slowdown when
streams are repeatedly closed and reopened, so I'm keeping that failed result visible for the
next performance pass instead of treating it as release-ready.
The failure checks also caught an older Unreal version returning a successful process exit after
a failed test. I've fixed that reporting path so build tools can see the failure too.

A fresh, careful review of the whole plugin, checking whether it's ready for real productions,
turned up a list of things to fix, and I've started working through them. These changes are still
unreleased.

The plugin now refuses to take over another sender's name, recovers more cleanly when another
program crashes while sharing a picture, and handles opening or resizing streams more carefully.
Closing a stream also has a stronger guarantee that queued setup cannot bring it back.

I found two more problems by checking real pictures with the graphics tools enabled. Those fixes
make Unreal wait until the picture is ready before sharing it. That extra waiting can affect frame
time, especially on Unreal 5.3, so performance still needs checking in the scene you plan to ship.
The graphics checks also caught a problem in how older Unreal versions prepare a picture for
sharing. I've added the missing step for Unreal 5.3 through 5.5.

There are now tests that compare every pixel against a known picture, including pictures sent by
a separate program. The rest of the review's list is still to do; this first batch does not mean
the whole release is ready.

## AUGUST 2026 UPDATES

**Version 1.0.0 is here.** After a long stretch of testing, fixing and proving things, the plugin is
out of beta.

I want to be straight about what that means. It does not mean the plugin suddenly does more than it
did last month. It means I can now show you why I trust it. Every supported version of Unreal gets a
real packaged game built and launched automatically, streams get opened and closed hundreds of
times, and an independent checker outside the plugin confirms the picture is genuinely being
published. If any of that stops being true, the release stops. That is the difference between beta
and 1.0.0 for me.

The big things this month:

- **Sending your game viewport is now properly tested, not just assumed to work.** Sending a render
  target has been well covered for a while, but sending the actual game window went untested, which
  is a bit embarrassing given it is one of the two things people use this for. There is now a test
  that opens a viewport sender in a real packaged game, waits for actual frames to be presented, and
  then checks from the outside that the stream is really there, really the right size, and really
  updating. Not "the function returned true", but "another program can see it".
- **Resizing your game window while sending the viewport no longer crashes it.** This one was a real
  bug, and the new test above is exactly what found it. If you changed resolution, resized the
  window, or went fullscreen while streaming your viewport, the game could die on the spot. It was
  the plugin holding on to the old window buffers for a fraction of a second too long. It lets go at
  the right moment now, and resizing mid-stream is safe.
- **A threading fix specific to Unreal 5.3.** On 5.3 only, the way the plugin hooked into Unreal's
  frame-presentation callback could in theory collide with the engine doing the same thing at the
  same moment. Rare, but real, and the sort of thing that produces a crash nobody can reproduce.
  Fixed for 5.3, and left alone on 5.4 and newer where the engine already handles it.
- **The documentation now matches what the plugin actually does.** A few pages had drifted and were
  describing behaviour that had changed. The colour space options, what happens when you hand the
  receiver a render target that does not match, what Set Max Senders gives you back, and where the
  Spout file ends up for each way of installing. All corrected, and there is now an automatic check
  that fails the release if the docs and the code ever disagree again.

Smaller things worth mentioning: publishing your viewport to several Spout names at once got a lot
cheaper, streams left running when you quit no longer risk taking the process down with them, and
every release archive is now opened back up and inspected before it goes anywhere near you.

Same scope as always: Windows, DirectX 12, Unreal 5.3 through 5.8.

---

## JULY 2026 UPDATES

A crash fix and a packaging fix month. Later in the month I also did a full audit of the plugin, hunting specifically for the things that made packaged games misbehave, and fixed what I found. Right at the end of the month I turned my attention to proving all of it, and to the documentation, which had quietly fallen a long way behind.

Late July, the "actually prove it works" pass:

- **I now package a real game and run it, on every Unreal version I support.** This is the big one. Up to now I could tell you the plugin compiled on 5.3 through 5.8, but compiling is not the same as working. So I built a tiny test project whose only job is to be packaged and launched with nobody watching. It starts up, opens a sender ten times, opens a receiver ten times, closes and instantly reopens the same stream, travels back and forth between two levels five times with a stream running the whole way, checks that nothing is left advertising itself after it closes, and then shuts down with a stream still going, which is the moment things used to fall over. It does all of that three times per Unreal version, in both the normal and the final shipping build. If any step does not happen, it fails and tells me which one.
- **I check that the right Spout file actually loaded, not just that it is sitting there.** These are different things and I had been treating them as the same. The test now asks Windows itself which Spout file is loaded into the running game and where it came from, and compares that against where I put it. If it ever picked up a different copy from somewhere else on the machine, that is now a failure instead of a mystery.
- **Speed measurements, finally.** There were no performance numbers anywhere, just opinions. Now there are nine measured scenarios: 1080p and 4K sending, 1080p and 4K receiving, several streams at once, the slower fallback mode, a receiver sitting idle while nothing new arrives, constant resizing and reconnecting, and streams starting and stopping over and over. Each one records not just the average but the worst frames, which is what you actually feel. If a scenario cannot genuinely run, it says so rather than quietly reporting zeros.
- **The documentation was wrong, and it is not wrong any more.** This one was overdue and slightly embarrassing. The manual, the PDF and the website all still said version 0.0.5 while the plugin was on 0.0.9, because the version was typed in by hand in three places instead of being read from the plugin itself. They also described a colour feature I deleted, listed a dependency I removed, told you a function protected something it does not protect, and completely left out one of the nodes you can actually use. All fixed, and the version is now read straight from the plugin so it cannot drift again.
- **A checker that stops the docs drifting again.** Rather than fix it and hope, there is now an automatic check that reads the plugin's own source and makes sure the documentation still agrees with it: the version, which Unreal versions are supported, which formats work, which nodes exist. If they ever disagree, a release simply stops.
- **The plugin now explains where its files go.** There are five genuinely different places the core Spout file ends up depending on how you are using the plugin, and confusing them is far and away the most common reason people write to me saying it will not load. All five are now written out plainly in the readme, in one table.
- **The readme ships inside the download.** Small thing, but if you unzip the plugin you now get the instructions with it instead of having to go find them.
- **Downloads cannot accidentally contain my internal stuff.** The release now refuses to build if the zip picked up test projects, build scripts, working notes or anything else that is mine rather than yours.
- **Older Unreal versions are properly supported again in writing.** The readme still said support started at 5.5 and that 5.3 and 5.4 could not be built, which stopped being true a while ago. It now says 5.3 through 5.8, which is what I actually test.

- **Packaged games actually work now.** This one was sneaky. When you package your project, Unreal puts the core Spout file in a different spot than it does in the editor, right next to your game's exe. The plugin was only looking in its usual editor spots, could not find the file, and quietly turned itself off. So your project would package fine, run fine, and then Spout would just do nothing. The plugin now checks all the right places, including next to your game's exe, so packaged builds pick it up like they should.
- **Packaging without Visual Studio is possible again for the download versions.** My release script was cleaning out a folder that looked like build junk, but it actually held the prebuilt pieces Unreal needs to package a project when you do not have a compiler installed. Those pieces now stay in every download. Quick note: for a no-compiler setup the plugin has to sit in the engine's own plugins folder rather than your project folder, that is just how Unreal works.
- **No more broken packages for other platforms.** The plugin now clearly tells Unreal it is Windows-only. Before, if you packaged your project for another platform, Unreal would still try to cook the plugin's example content there, trip over the missing Windows-only parts, and could fail your whole package. Now it just skips the plugin on those platforms.
- **Fixed a stale picture when you switch quality settings mid-stream.** If you changed the format of what you were sending, say from a regular color texture to an HDR one, without changing the resolution, the stream could silently freeze on the last old frame. The plugin now notices the change and rebuilds itself, same as the receiving side already did.
- **Sending your game view to several apps at once got a lot cheaper.** If you were sending the same game view out under two or three different names, each one used to do the full expensive round trip separately. Now they all share one, so sending to three places costs about the same as sending to one.
- **Smoother sending in general.** I found the plugin was redoing a costly setup step on almost every single frame when sending the game view, because of the way the graphics card cycles through a few different image buffers behind the scenes. It now remembers all of them, so that work happens once instead of constantly.
- **The plugin tells you when your render target is the wrong format.** If you pointed the receiver at a render target whose format did not match the incoming video, it just stayed black and you got no explanation. Now it writes a clear note in the log telling you both formats so you know exactly what to change. It leaves your asset alone rather than quietly rewriting it behind your back.
- **Senders stop when you press Stop.** Before, if you started a stream in the editor preview and then stopped it, other apps kept seeing the stream frozen on its last frame until you closed Unreal entirely. Now it shuts down properly when you stop.
- **Spring cleaning.** Removed a few hundred lines of an old unfinished color-adjustment feature that was never actually switched on. Less baggage, smaller plugin, one less thing to trip over.

Earlier in July:

- **You can build and package your own project with it now.** Someone grabbed a ready-made download and it ran fine in the editor, but the moment they tried to compile or package their own project it fell over with a confusing "could not find definition for module" error. The problem was that those free downloads were shipping without the source files, and Unreal actually needs those any time it compiles or cooks a build, even when it is not changing a thing. I put the source back into every download, so now you can drop the plugin in and compile or package your project like normal. The ready-to-run files are still bundled too, so if you only ever use it live in the editor, nothing changes for you.
- **Fixed the crash when you send with a downloaded build.** A few people hit an instant crash the moment they used a Spout Sender node, especially on Event Tick, when running one of the ready-made (non-source) downloads. Turned out two things were going wrong. First, the core Spout file that does all the actual work was not even getting bundled into the download, so it simply was not there. Second, even when it was there, the plugin waited until the very last second to go looking for it and then checked the wrong place. Both are fixed now: the file is packed into every release, and the plugin loads it up front from the right spot, so sending just works.
- **No more scary crash if that file is ever missing.** If the core Spout file somehow still is not there, the plugin now quietly switches Spout off and leaves you a clear note in the log, instead of crashing. You get a plugin that does nothing rather than an editor that falls over.
- **Safer releases from my end.** I added a step to my build process that packs that core file in and refuses to publish a release without it, so a broken download should not reach you in the first place.

---

## JUNE 2026 UPDATES

This month was all about cleaning up and tightening the loose ends.

- **New "Close Receiver" button.** You can now cleanly shut down a video feed you were pulling in. This is super handy if you're switching between lots of different sources during a long session. Before, things could quietly pile up in the background. Think of it as the partner to the "Close Sender" we already had.
- **Colors look right now.** The plugin got smarter about color. Your normal everyday feeds look exactly the same as before, but the fancier high-quality ones (10-bit and floating point) now get handled properly instead of looking a little off.
- **No more garbled picture when a source changes on the fly.** If whatever you were receiving suddenly switched its format mid-stream, you could occasionally get a garbled or dropped image. Fixed, it just quietly rebuilds itself now and keeps going.
- **Plugged a slow memory leak.** There was a spot where a little bit of memory got left behind every single time, slowly adding up. Sealed it.
- **Squashed some behind-the-scenes timing bugs.** A couple of rare hiccups that could cause glitches or a crash when things were starting up and shutting down at the same moment. Gone.
- **Made the sending side a touch smoother.** Moved a heavy operation out of a tight spot so you don't get a tiny stutter every frame.

---

## MAY 2026 UPDATES

The "make it actually work when you ship it" month.

- **The big one: packaged builds load properly now.** If you ever ran into that frustrating *"module SpoutPlugin could not be loaded"* error, this fixes it. Precompiled and packaged versions now find everything they need.
- **Friendlier when something's missing.** The plugin now loads its core file in a safer, more forgiving way, and if that file is ever missing you'll get a clear message telling you exactly what's wrong, instead of a cryptic failure that leaves you guessing.
- **Tidied up how files get bundled.** I replaced some old, fragile copy-the-file-around logic with Unreal's proper built-in way of doing it, so things land in the right place whether you're building normally, packaging, or shipping a release zip.
- **Better docs + Windows-only label.** Added troubleshooting steps to the README, and officially marked the plugin as Windows 64-bit only (which is all it's ever supported anyway).

---

## APRIL 2026 UPDATES

Performance month, all about making the receiving side faster.

- **Video takes the fast lane now.** On the receiving side, frames go straight onto the graphics card instead of taking a slow detour through the regular processor every single frame. Smoother, lighter, less overhead.
- **A safety switch.** Added a toggle (`r.Spout.GPUReceiver`) so you can flip between the new fast path and the old one, just in case you ever need to.
- **Names don't clash anymore.** Fixed a quirk where a sender and a receiver sharing the same name could trip over each other.
- **Lots of little color and stability fixes** tucked away under the hood.

---

## THE EARLY DAYS

Where it all started.

**v0.0.2**
- Some minor bug fixes.
- Added HDR capture support when using SceneCapture2D. For the best-looking results, set your Capture Source to *Final Color (HDR in Linear Working Color Space)* paired with an *RGB8 sRGB* Render Target.

**v0.0.1**
- The very first release.
