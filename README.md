# vayu-fingerprint-linux

Working Goodix (`GF_CHIP_3626ZS1`, `qtechglobal`) hardware fingerprint stack for **Poco X3 Pro (`vayu` / SM8150)** running **Debian 13 (`trixie`) arm64 + Liquorix 7.1.12 + `sysvinit` + `elogind` + KDE Plasma 6.8.4 Wayland**.

> **Note:** No proprietary vendor libraries, TrustZone TAs, or user biometric templates are included in this repository.

## Hardware Details (Verified on `vayu`)
- Sensor: Goodix `GF_CHIP_3626ZS1` (`qtechglobal`, TrustZone TA `gfvayu`)
- Power rail: `pm8150_l17` at `3.0V` (`3000000 uV`, `regulator-always-on` / `regulator-boot-on`)
- GPIOs (`/dev/gpiochip3` / `3100000.pinctrl`): `RST_N` = `37`, `IRQ` = `120` (`IRQF_TRIGGER_RISING | IRQF_ONESHOT`)
- Netlink protocol: `25` (`NETLINK_TEST`)
- UFS RPMB device: `/dev/sg1` (`0:0:0:49476`, requires `CONFIG_CHR_DEV_SG=m` / `sg.ko`)

## Architecture
- `kernel/qcom_qseecom_mobile/`: Based on `nyl/linux-qseecom-mobile` with fixes:
  - `QSEECOM_MOBILE_IOC_SEND_MOD_CMD` for DMA bounce buffers
  - Exact `req_size`/`rsp_size` forwarded to TrustZone (fixes CBOR `keymaster64` / `gatekeeper` failures)
  - Per-`file` listener ownership (`listener->owner`) so closing secondary handles does not drop RPMB/FS listeners
  - Multi-TA `app_cache[8]` (keeps `keymaster64` and `gfvayu` resident)
- `kernel/goodix_vayu/`: Character device `/dev/goodix_fp`, GPIO/IRQ + netlink 25 driver (silences `GF_IOC_INPUT_KEY_EVENT` and debug IRQ logs)
- `kernel/qup_clk_on/`: Enables `GCC_QUPV3_WRAP_0/1` clocks (13/13)
- `kernel/qcom_scm_patch/`: Adds `qcom,sm8150-cdp` to `qcom_scm_qseecom_allowlist` and exports raw QSEECom SMC helpers
- `shims/`: Open-source Android bionic shims (`libion_shim.c` over `/dev/dma_heap/system`, `libqseecom_shim.c` over `/dev/qseecom_mobile` with listener support & mutex locking, `liblog_shim.c`, `libgk_props.c`, `libufs_query_shim.c`)
- `daemon/`:
  - `tz_listener_main.c` + `listener_worker.c` (QSEE Listeners `10` FS and `28672` GPFS → `/var/lib/tz-qsee-fingerprintd/templates/`)
  - `vayu_fpd.c`: Persistent Goodix daemon (`GatekeeperHalDevice` initialized **before** `gfvayu open()` to prevent TZ races; supports `PING`, `AUTH`, `ENROLL`, `REMOVE`)
  - `vayu_fprint_dbus.py`: Native `net.reactivated.Fprint` D-Bus bridge (no `fprintd` / no `systemd`) for **KDE System Settings → Users → Fingerprint Authentication**
  - `pam_vayu_fp.c` + `vayu_fp_verify.c`: PAM module (`timeout=N`) + setuid-root helper for `kde-fingerprint`, `sddm`, `sudo`, `sudo-i`, `polkit-1`
  - `vayu_fp_ctl.c` + `vayu_fp_settings.py`: Standalone Breeze-styled GUI app
- `etc/`: `vayu-fp-backend` sysvinit script, D-Bus policy, `.desktop` entry

## Credits
- `qcom-qseecom-mobile` & `listener_worker.c`: Nitescu Ion Laurentiu (`nyl/linux-qseecom-mobile`)
