# Example firmware for the iPad2,1

A minimal Nerves project that uses `nerves_system_ipad2_1` from the parent
directory. It brings up USB networking (the iPad hands the computer an
address), SSH with the keys in `~/.ssh/id_*.pub`, and the IEx prompt on the
iPad's screen.

Read the system's [README](../README.md) first, including its warning, then:

```sh
export MIX_TARGET=ipad2_1
mix deps.get
mix firmware
mix ipad2.prepare --yes
mix ipad2.install root@IPAD-ADDRESS
```

`NERVES_SSH_EXTRA_KEYS` adds public key files to the ones the firmware
accepts, separated by `:`.
