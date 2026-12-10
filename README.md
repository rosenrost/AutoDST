# AutoDST

A small program for Atari ST/STE/TT and similar machines that automatically switches the system clock to and from daylight saving time (DST).

``AUTODST.PRG`` is an AUTO folder program that stays resident in memory:

* At boot time it reads ``AUTODST.INI``, checks the clock against the rules and adjusts it if a time change was missed while the machine was switched off.
* It then hooks into the GEMDOS trap (XBRA ID ``ADST``). At most once per second, on the next GEMDOS call, it checks whether the clock has to be changed. So time changes also happen while the machine is running, e.g. overnight.
* The current DST status is written back to ``AUTODST.INI``. Only the digit after ``status=`` is overwritten, so comments and formatting are preserved.
* If the clock is set manually (a jump of 5 minutes or more), the DST status is derived from the new time instead of "correcting" the clock. If the new time is ambiguous (e.g. the hour that occurs twice when DST ends), the status is kept.

## Usage

Download the [latest release](https://github.com/rosenrost/AutoDST/releases/latest) package.

1. Copy ``AUTODST.INI`` to the root folder of the boot drive and edit it as described below. **Make sure to set the current DST status correctly!**
2. Copy ``AUTODST.PRG`` to the ``AUTO`` folder of the boot drive.

At boot time a short message shows the current status (and time zone name, if configured) and whether the clock was set forward or back. If ``AUTODST.INI`` cannot be found or contains an invalid rule, an error message is shown and the program does not stay resident. Running it a second time only reports that it is already installed.

``AUTODST.INI`` must be writable. If the status cannot be saved (e.g. write-protected floppy), a warning is shown at boot time and the program retries every 10 minutes instead of accessing the drive constantly.

### Notes

* AutoDST must be started from the ``AUTO`` folder. ``AUTODST.INI`` is looked up on the current drive, which at that time is the boot drive.
* The Atari clock is expected to run in local time.
* AutoDST is intended for TOS and EmuTOS. Under MiNT or MagiC, GEMDOS calls are handled by the kernel and the hook may not work.
* If the clock was never set (e.g. an ST without a real-time clock booting with the TOS default date), AutoDST may adjust the wrong time and save a wrong status. As soon as the clock is set correctly, the status is derived from the new time again.

## Configuration

``AUTODST.INI`` can be edited with any text editor. The example file is provided with explanatory comments.

The following variables are used:

``status`` Current DST status (0=off, 1=on). Updated automatically by AutoDST.

``tzstd`` Name of the time zone for standard time (optional, up to 11 characters, only used in the startup message)

``tzdst`` Name of the time zone for daylight saving time (optional, up to 11 characters, only used in the startup message)

``from`` Rule for the start of daylight saving time

``to`` Rule for the end of daylight saving time

Also note the following:
* Variable names are case-insensitive.
* Spaces before and after names and values are removed.
* Blank lines are ignored.
* Lines starting with "#" are comments and are ignored.
* Comments at the end of a line (starting with "#") are allowed.
* ``status``, ``from`` and ``to`` are required.

## Rules

Each rule consists of three fields separated by spaces: day, month, time (24-hour format).

Day: weekday (Sun, Mon, Tue, Wed, Thu, Fri, Sat) followed by an indicator (1..4 = first..fourth, -1..-4 = last..fourth to last; "+1".."+4" is accepted as well)<br/>
Month: Jan, Feb, Mar, Apr, May, Jun, Jul, Aug, Sep, Oct, Nov, Dec<br/>
Time: HH:MM

* The ``from`` time is given in standard time, the ``to`` time in daylight saving time, i.e. both as shown by the clock at the moment of the change.
* The time can also be 24:00, meaning the end of that day. This allows rules like "the day following the last Thursday in October" (see the example for Egypt below).
* If ``to`` lies before ``from`` in the year (southern hemisphere), this is handled automatically.

### Examples

European Summer Time is from the last Sunday in March at 2:00 AM to the last Sunday in October at 3:00 AM:
```
from=Sun-1 Mar 02:00
to=Sun-1 Oct 03:00
```

USA: Second Sunday in March at 2:00 AM to first Sunday in November at 2:00 AM
```
from=Sun+2 Mar 02:00
to=Sun+1 Nov 02:00
```

Egyptian Summer Time in 2024 is from the last Friday in April at 12:00 AM to the day following the last Thursday in October at 12:00 AM.
```
from=Fri-1 Apr 00:00
to=Thu-1 Oct 24:00
```

## Compiling

To compile the software, Vincent Rivière's *m68k-atari-mint* cross-tools, the *libcmini* library and *bash* are required.

Type ``make`` to build ``autodst.prg``, or ``make release`` to create a ZIP file with ``AUTODST.PRG`` and ``AUTODST.INI`` in the ``release`` directory.

If the library is not installed in ``/usr/local/lib/libcmini``, the path must be specified when calling ``make`` (either on the command line or as an environment variable):

```
$ make LIBCMINI_DIR=/your/path/to/libcmini
```

By default the program uses GEMDOS functions only (``-DGEMDOS_ONLY`` in the ``Makefile``). Without it, standard C functions (*stdio.h*, *time.h*) are used for reading the INI file, messages and getting the time at startup; the resident part always uses GEMDOS only. In that case the ``TZ`` environment variable must not be set.
