ROB RUN Internal - USB stick contents
=====================================

This folder is the COMPLETE contents of the bootable USB stick.

How to make the USB:
1. Format a USB stick as FAT32.
2. Copy EVERYTHING in this folder to the USB root (so you get
   USB:\memory.efi , USB:\startup.nsh , USB:\EFI\Boot\bootx64.efi).
3. Reboot, boot from the USB (F8/F11/F12 depending on the motherboard).
4. You should see a BLUE screen: "Driver seems to be working as expected!"
   Windows then boots normally with the driver loaded.

Files:
- memory.efi            : the UEFI runtime driver (read/write/alloc/protect)
- startup.nsh           : boot script that loads memory.efi
- EFI\Boot\bootx64.efi  : the UEFI shell

After booting from the USB, launch ROB RUN and double-click MedaMan.exe.
