# Usage {#usage}

This page covers day-to-day operation of `openpressod`.

---

## Service management

`openpressod` is managed by systemd. The daemon stays in the foreground and does not daemonize itself; systemd handles lifecycle, logging, and restart policy.

**Start the service:**

```sh
sudo systemctl start openpressod
```

**Stop the service:**

```sh
sudo systemctl stop openpressod
```

**Enable automatic startup at boot:**

```sh
sudo systemctl enable openpressod
```

**Enable and start in one command:**

```sh
sudo systemctl enable --now openpressod
```

**Check service status:**

```sh
systemctl status openpressod
```

**Follow live logs:**

```sh
journalctl -u openpressod -f
```

**Inspect the installed unit file:**

```sh
systemctl cat openpressod
```

> **Configuration reload:** `openpressod` does **not** support `SIGHUP`-based configuration reload. After editing `@OPENPRESSOD_CONFIG_PATH@`, restart the service for changes to take effect:
>
> ```sh
> sudo systemctl restart openpressod
> ```

---

## Command-line options

When running `openpressod` directly, you can pass command-line options or set environment variables to configure its behavior.

**Synopsis:**

```text
openpressod [-h|--help] [-v|--version] [-c|--conf <path>]
```

**Options:**

* `-h`, `--help`
  Print help message and exit.
* `-v`, `--version`
  Print version information and exit.
* `-c`, `--conf <path>`
  Path to the daemon configuration file. Can also be set via the `OPENPRESSOD_CONFIG_PATH` environment variable. Defaults to `@OPENPRESSOD_CONFIG_PATH@`.

**Environment Variables:**

* `OPENPRESSOD_CONFIG_PATH`
  Specifies the path to the daemon configuration file. Overridden by the `-c`/`--conf` command-line option if specified.

---

## openpresso-ctl

`openpresso-ctl` is the companion command-line client for `openpressod`. It can be used to control and monitor the daemon from the terminal — querying machine state, managing brew profiles, adjusting user settings, and streaming live sensor data.

It connects to the daemon over the Unix domain socket (or TCP) using the gRPC interface. Refer to the `openpresso-ctl` documentation for the full command reference.

---

## Direct gRPC access

Any gRPC client generated from the protobuf definitions in [`openpresso-proto`](https://github.com/openpresso/openpresso-proto) can connect to the daemon directly.

Connect to the Unix domain socket:

```
unix://@OPENPRESSOD_SOCKET_PATH@
```

If TCP is enabled in the configuration, connect to the configured address and port (default `0.0.0.0:5001`). The daemon handles multiple concurrent client connections.

## Browser access

Set `http_enable = true` under `[service]` to serve gRPC-Web. The default HTTP bind address is `0.0.0.0:80`. To serve the OpenPresso UI from the same address, place the built UI files in `ui_assets_folder` and set `ui_enable = true` under `[service]`. Open the daemon's HTTP address in a browser.

---

## Security considerations

Enabling HTTP with the default bind address exposes machine-control RPCs on all IPv4 interfaces. The daemon provides **no built-in authentication, authorization, or transport encryption** for HTTP or native gRPC over TCP. In case of untrusted network restrict network access through interface binding, firewall rules, or a separate authenticated gateway.

See [Configuration](@ref config) for the relevant `[service]` keys.
