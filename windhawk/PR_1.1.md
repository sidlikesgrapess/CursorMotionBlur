Fixes a user-reported pointer-size bug, adds the Start-menu layering m417z suggested, and lowers CPU use.

<!-- ⚠️ Please keep the template below intact and fill in the relevant sections. Any additional content can be placed above the template. -->

## Changelog

If this pull request updates an existing mod, describe the changes inside the changelog markers:

<!-- changelog:start -->

* The blur now shows above the Start menu, Search and the notification centre: explorer.exe creates the overlay window in a higher band with `CreateWindowInBand` (as suggested), and the mod's own process draws into it. Nothing else runs in explorer.exe.
* New "Minimum blur speed" setting: slower movements draw no blur and use almost no CPU.
* Trail opacity now means what it says: 100% looks solid (the overlapping copies used to add up to about 60%), and the fade holds near full strength behind the pointer.
* New defaults: opacity 50, minimum blur speed 29 cm/s, trail 25 ms, hiding on above 30 cm/s. Trail opacity is stored under a new name, so everyone starts from 50 (an old 92 would now look nearly solid).
* The blur now matches the pointer size set in Windows; before, it was always drawn at size 1. Large pointers stay sharp.
* The blur now works over administrator windows, such as Task Manager or a terminal run as administrator.
* No CPU at all while idle: window activations come from the shell hook instead of polling.
* README: limitation, resource use with benchmarks, troubleshooting.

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
