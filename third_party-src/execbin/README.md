# ExecBin

# Microsoft® Windows™ is a registered trademark of Microsoft® Corporation. This name is used for referential use only, and does not aim to usurp copyrights from Microsoft. Microsoft Ⓒ 2025 All rights reserved. All resources belong to Microsoft Corporation.

## Information

ExecBin is a QtWidgets recreation of the Windows "Run" dialog. This was originally part of [VistaThemePlasma](https://gitgud.io/catpswin56/vistathemeplasma) as an extra component.

You can configure the app's position and shortcuts through a settings dialog by clicking the Run icon.

### NOTE FOR WAYLAND USERS

You'll need to set the app's position manually through a KWin rule. This is due to the Wayland protocol not allowing apps to control the position of their own windows, and I currently don't know how to work around this.

## Installation 

1. Clone the repository
2. Within the repository, run:
```sh
$ sh install.sh # you may also pass --ninja as an argument to compile with Ninja instead
```
3. ExecBin will be installed at ``/usr/bin/execbin``
4. To only show the close caption button, run
```sh
$ sh add_rule.sh
```
to add a KWin rule that takes care of this. Credits go to [WackyIdeas](https://gitgud.io/wackyideas) for the original script

## Screenshot

![execbin](screenshots/execbin.png)

## TODO

- [X] Show an error message when a file isn't found
- [X] Add command history (Up / Down, the completion list while typing; the last 26 commands)
- [X] Add a way to personalize the dialog position
- [X] Find workaround for positioning under Wayland (the compositor reads x, y and autoPos from `~/.config/catpswin56/execbin.conf`; Wayhorn does)
- [X] Add support for modifying and adding "shortcuts" 
