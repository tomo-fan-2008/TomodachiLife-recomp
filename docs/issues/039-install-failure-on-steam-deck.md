# #39: Install failure on Steam deck

- **State:** closed
- **Author:** @LanHikari64
- **Created:** 2026-11-05 · **Last update:** 2026-11-06 · **Closed:** 2026-11-06
- **Labels:** none
- **URL:** https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/39
- **Comments:** 2

## Original report

I put in the command and I get this back:

(125)(deck@steamdeck Tomodachi-Life-PC)$ distrobox create --name tomodachi --image docker.io/library/archlinux:latest
distrobox enter tomodachi
scripts/linux/install.sh ~/home/deck/Desktop/New Folder/Tomodachi-Life-PC/extracted
Creating 'tomodachi' using image docker.io/library/archlinux:latest      [ OK ]
Distrobox 'tomodachi' successfully created.
To enter, run:

distrobox enter tomodachi

Starting container...                            [ OK ]
Installing basic packages...                     [ OK ]
Setting up devpts mounts...                      [ OK ]
Setting up read-only mounts...                   [ OK ]
Setting up read-write mounts...                  [ OK ]
Setting up host's sockets integration...         [ OK ]
Integrating host's themes, icons, fonts...       [ OK ]
Setting up distrobox profile...                  [ OK ]
Setting up sudo...                               [ OK ]
Setting up user's group list...                  [ OK ]
Setting up existing user - shell...              [ OK ]
Setting up existing user - groups...             [ OK ]
Ensuring user's access...                        [ OK ]

Container Setup Complete!
📦[deck@tomodachi Tomodachi-Life-PC]$ 

So I assume it installed correctly, but when I  open the applications menu shortcut I get an empty terminal window with:
 📦[deck@tomodachi ~]$ 

and nothing happens.

## Comments

### @LanHikari64 — 2026-11-05

the "extracted" folder has a romfs and exefs folder in it with the dump and i pasted the command in so I'm unsure what I did wrong

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/39#issuecomment-6672728036>

### @LanHikari64 — 2026-11-06

I believe I have found the issue. For some reason, it couldn't find the install script, but when I changed the command to the location of the install.sh, it worked. I didn't move it from where it is supposed to be, the command just didn't lead to it, I guess.

<https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/39#issuecomment-6674223406>

---
*Captured 2026-12-15 from https://github.com/josiahg2502-glitch/TomodachiLife-recomp/issues/39 (GitHub API). Bodies and comments verbatim; images/links point at their original GitHub/Discord URLs.*
