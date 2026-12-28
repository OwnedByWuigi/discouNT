<h2>discouNT operating system</h2>

<img src="docs/readme/demo.png" height="500px">
<br>
<i>discouNT with Program Manager open (720p)</i>
<br><br>

discouNT is a from-scratch operating system designed to be compatible with Windows NT.

Although it uses some code from WINE and ReactOS, **it is not a fork of either.**

### Supported architectures and hardware

discouNT currently supports x86, AMD64 and LoongArch64.

discouNT supports IDE and SATA CD and hard drives, with experimental support for USB.

discouNT can theoretically be booted on real x86 and AMD64 hardware, though I do not know if it is bootable on real LA64 hardware.

### Credits

FreeDOS team - FreeDOS kernel (/compat/dos/kernel), FreeDOS command.com (/compat/dos/command) for the VDM.

Microsoft - WDF source (/compat/wdf)

ReactOS team - MSGINA source (/dlls/msgina), wininet source (dlls/wininet)

WINE team - Basically all of the user-mode apps (/apps)