Fixes three user-reported bugs: a trail drawn across the screen with PowerToys Cursor Wrap (fixes #6937), flickering hover highlights in Office menus, and a blur larger than the pointer at 125% scaling (reported on Reddit, confirmed fixed by the reporter).

<!-- ⚠️ Please keep the template below intact and fill in the relevant sections. Any additional content can be placed above the template. -->

## Changelog

If this pull request updates an existing mod, describe the changes inside the changelog markers:

<!-- changelog:start -->

* No more trail across the screen when the pointer jumps across a large part of the screen, such as with PowerToys Cursor Wrap.
* Fixes flickering hover highlights in Office menus (such as Excel's recent files) while the blur is drawn. The overlay window used to move and resize with the blur on every frame, and Windows reports each of those changes to the window under the pointer as a mouse move. Now the window stays put while the pointer is still and only its picture changes.
* The blur is now the same size as the pointer at 125% and 175% scaling; it was drawn up to 25% larger there. Windows scales the pointer in steps (the same size at 100% and 125%), not by the exact scaling.
* A new pointer size is picked up the next time the mouse moves after a pause; before, the blur kept the old size until the mod was restarted.
* A little less CPU for the mod and dwm.exe while the blur is drawn. Memory goes up to 7-8 MB (more on larger screens) for short bursts while the blur is drawn (the window is now larger than the blur) and drops back once the mouse stops.

<!-- changelog:end -->

## Mod authorship

If this pull request introduces a new mod, please complete the section below.

This mod was created by:

- - [ ] The submitter, without AI assistance
- - [ ] The submitter, with AI assistance
- - [ ] Claude
- - [ ] ChatGPT
- - [ ] Gemini
- - [ ] Another AI (please specify): 
- - [ ] Other (please specify): 

Please select the options that best apply. Your selection does not affect the acceptance criteria, but it helps reviewers understand the context of the code and provide relevant feedback.
