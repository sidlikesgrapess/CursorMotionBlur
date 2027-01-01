Fixes two user-reported bugs: hiding the pointer reset cursors set by other tools (sidlikesgrapess/CursorMotionBlur#7), and the blur was too big for pointers smaller than the normal size (sidlikesgrapess/CursorMotionBlur#8). Both were tested here; the reporters haven't confirmed the fixes yet.

<!-- ⚠️ Please keep the template below intact and fill in the relevant sections. Any additional content can be placed above the template. -->

## Changelog

If this pull request updates an existing mod, describe the changes inside the changelog markers:

<!-- changelog:start -->

* Hiding the pointer no longer resets cursors set by other tools, such as Mouse Cursor Themes. The cursors in use are saved first and the same ones are put back; before, the Windows cursor scheme was reloaded. Based on intel1337's fix, with small additions.
* Cursors changed by another tool are picked up the next time the mouse moves after a pause.
* The blur now has the right size for pointers smaller than the normal size (reported by david43434, also fixed by leandroribeir0 in their pull request), and for large cursors that apps draw themselves.
* Animated cursors set by another tool are no longer hidden.
* Shorter description, and a donation link.

<!-- changelog:end -->

## Mod authorship

If this pull request introduces a new mod, please complete the section below.

This mod was created by:

- - [ ] The submitter, without AI assistance
- - [x] The submitter, with AI assistance
- - [x] Claude
- - [ ] ChatGPT
- - [ ] Gemini
- - [ ] Another AI (please specify): 
- - [ ] Other (please specify): 

Please select the options that best apply. Your selection does not affect the acceptance criteria, but it helps reviewers understand the context of the code and provide relevant feedback.
