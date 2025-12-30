# macsmc_peek

A small read-only debugfs helper module for Asahi Linux that allows peeking at Apple SMC keys via the existing macsmc driver.

This is intended as a debugging / reverse-engineering tool, not a polished sensor driver, however it does include an `hwmon` interface that works with M2 macs and can be edited to use your own keys.

Use make to compile and install it. `sudo make install` will automatically do it for you. Make sure you have the kernel headers installed.

## What this does

`macsmc_peek` exposes a simple debugfs interface that lets you:
- Query arbitrary 4-character Apple SMC keys
- Inspect raw values, types, sizes, and flags
- Dump the list of all available SMC keys on the system
- `hwmon` interface that can be used with `sensors` with pre-loaded keys for M2

Example sensors output on M2:
```
macsmc_peek-isa-0000
Adapter: ISA adapter
DC-in voltage VD0R:            20.31 V
PBus rail voltage VP0R:        12.10 V
CPU hotspot Tp02:              +62.1°C
CPU hotspot Tp0A:              +56.7°C
CPU hotspot Tp0g:              +57.4°C
CPU hotspot Tp0o:              +57.7°C
GPU temp Tg0f:                 +48.0°C
Battery temp TB0T:             +29.9°C
CPU hotspot max:               +62.1°C
CPU hotspot average:           +58.5°C
DC-in total power PDTR:         8.16 W
System total power PSTR:        7.32 W
Battery discharge power PPBR: 752.02 mW
Heatpipe power PHPC:            2.03 W
3.3V rail power PO3R:         525.11 mW
5V rail power PO5R:            78.08 mW
Camera power PCMC:              0.00 W
DC-in current ID0R:           402.00 mA
3.3V rail current IO3R:        43.00 mA
Battery BMON current IO5R:      6.00 mA
Battery BMON current IPBR:     62.00 mA
Camera current ICMC:            0.00 A
```
Note: the hwmon interface probably only works completely on M2, but you can still read keys on other chips

It does not:
- modify SMC state
- write any keys

## How it works

The module attaches to the existing Asahi macsmc platform device and issues read-only key requests.

If no device tree match is available, it falls back to creating a synthetic child platform device under the detected SMC device (default: 23e400000.smc). 

This avoids requiring DT changes and keeps the module self-contained. However that also means this is NOT upstream-able.

## Debugfs interface

After loading the module, the following files appear:

```
/sys/kernel/debug/macsmc_peek/
├── req    # write: 4-char SMC key (e.g. "Tp01")
├── resp   # read: last response (raw hex + type)
└── list   # read: dump all SMC keys + type/size/flags
```

Read a single key
```
echo FNum | sudo tee /sys/kernel/debug/macsmc_peek/req
sudo cat /sys/kernel/debug/macsmc_peek/resp
```

The response shows:

```
key=464e756d type=ui8  size=1 flags=0x80 len=1 data=01
```

List all available keys:  
`sudo cat /sys/kernel/debug/macsmc_peek/list`


This dumps all keys known to the SMC along with their metadata.

## Module parameters

You can override the parent SMC device name if needed:

sudo insmod macsmc_peek.ko smc_parent_name=23e400000.smc

## Additional notes
See `keys.txt` for information on M2 smc keys.  
This was only tested on my 2022 macbook pro M2 running Asahi Fedora.  
This is kernel code, use at your own risk.