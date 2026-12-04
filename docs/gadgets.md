# Add-on gadgets for the sidebar

Drop a folder into `~/.local/share/vista-shell/gadgets/` (the gallery's "Get more gadgets online" opens it). It appears in the
Gadget Gallery with its icon, version and description, and can be dragged onto the sidebar.

`gadget.ini`: name, id, version, description, author, copyright, url, icon, height (px), refresh (s), panel (dark|glass|none), command.
The command runs in the folder every `refresh` seconds and prints the picture, one element per line:

    text|x|y|w|l/c/r|size_pt|bold 0/1|#rrggbb|text
    bar|x|y|w|h|fraction 0..1|#rrggbb
    image|x|y|w|h|file.png        rect|x|y|w|h|#rrggbbaa|radius

The gadget is 130 px wide. Gadgets are ordinary programs run as you: only install ones you trust.
See `local-assets/sample-gadgets/hello` for an example (`VISTA_GADGETS=<dir>` adds a search folder).
