# Commit messages

Players see commit messages. The launcher's Updates page lists the title of every commit an update brings, and the GitHub pre-release notes list them too. So write titles a player could follow, and add a player note when the change is something they will notice.

## Title

One line, plain words, what changed: `Arachnophobia Mode: blur spiders mid-battle too`, not `fix arachno shadow sync`.

## Player note

Add a `Player-Notes:` line to the closing block of the message, next to `Co-Authored-By:` and any other trailers. One to three short sentences, written for players: what they will see or can now do. Leave it out for changes players won't notice (build scripts, tests, refactors).

```
Live resolution switching, Arachnophobia Mode [BETA], updater fix

Developer details as usual: what changed in the code and why.

Player-Notes: Changing the resolution in F1 now applies right away, no restart. New Beta option blurs spiders into a soft blob.
Co-Authored-By: ...
```

Where it shows:

- The launcher: hover a line in the Updates page's "What's new" box to read the title and the note. Notes longer than 280 characters are cut.
- The GitHub pre-release notes: the note goes under the commit title.

A long note can wrap onto the next lines if they start with a space. The note must sit in that last block of the message, with no blank line between it and the other trailers, or GitHub's release notes won't pick it up (the launcher still will).
