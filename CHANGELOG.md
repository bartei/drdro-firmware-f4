# CHANGELOG

<!-- version list -->

## v0.8.0-beta.1 (2026-12-23)

### Bug Fixes

- **follow**: Never replay a link change on an empty line
  ([`85f85a4`](https://github.com/bartei/drdro-firmware-f4/commit/85f85a45464fc538e70729cba074bd68957c1959))

- **motion**: Initialize servo pulse cadence before TIM9 starts
  ([`bfbfd9d`](https://github.com/bartei/drdro-firmware-f4/commit/bfbfd9d109dfbe6cd722d04236a95770194c6bba))

- **protocol**: Reject a zero sync divisor
  ([`19be9dd`](https://github.com/bartei/drdro-firmware-f4/commit/19be9dd9d73ab5aaf0b8ac7f40401b039a58208d))

- **protocol**: Reject unusable servo float settings
  ([`2b8471c`](https://github.com/bartei/drdro-firmware-f4/commit/2b8471ca7c65f0662ff89c83353c2ad28a56f4c2))

- **ramps**: Drop the fractional carry when a sync divisor changes
  ([`1975891`](https://github.com/bartei/drdro-firmware-f4/commit/1975891dfcbf5cd45581d0d688fb043e8a7b4c03))

- **sim**: Fold repeated commands in the panel history
  ([`185a31c`](https://github.com/bartei/drdro-firmware-f4/commit/185a31c98960f6e4b5941f286373ef561373f327))

- **spindle**: Refuse a start whose bytes went stale
  ([`0ba9006`](https://github.com/bartei/drdro-firmware-f4/commit/0ba90061c0b2b98dc2c3fb36883771a8ec382157))

### Build System

- **spindle**: Add a bench environment that drives PA4
  ([`451da0a`](https://github.com/bartei/drdro-firmware-f4/commit/451da0abe595bda31e6f32b5bef0708d8d017c12))

### Chores

- **build**: Bump ststm32 platform to 20.0.0
  ([`4b3ecb9`](https://github.com/bartei/drdro-firmware-f4/commit/4b3ecb9c378fed888ce0b846a4b8db09245827c1))

### Documentation

- **sim**: List what to enter for the sample machines
  ([`8ff214f`](https://github.com/bartei/drdro-firmware-f4/commit/8ff214f856e5248d73cbb51e1886cffe535ded02))

- **sim**: Mention the adapter's --row check
  ([`346a632`](https://github.com/bartei/drdro-firmware-f4/commit/346a632f02587e65738f6b677ecab0b7ef9f20c3))

- **spindle**: Record the run-request wire contract and bench check
  ([`5de9d95`](https://github.com/bartei/drdro-firmware-f4/commit/5de9d95fc05165e49d6174266119c907b720fe27))

### Features

- **follow**: Add following-error calculation
  ([`a1b2957`](https://github.com/bartei/drdro-firmware-f4/commit/a1b295746d3f9656a5c502075206d1c6fda6f685))

- **follow**: Add link command and sample the monitor
  ([`286555a`](https://github.com/bartei/drdro-firmware-f4/commit/286555aa165da337c56e4ef54ef200ba628ce856))

- **protocol**: Expose requested servo steps as a read-only diagnostic
  ([`c2831f5`](https://github.com/bartei/drdro-firmware-f4/commit/c2831f5f670b03f23fbb89b184a006b3cf2dc3d4))

- **protocol**: Report per-scale sync flags in sta
  ([`ebca822`](https://github.com/bartei/drdro-firmware-f4/commit/ebca822d0b3443998f205394ada1a435f75b5f6c))

- **sim**: Add a Kivy control panel to the virtual board
  ([`b4c9366`](https://github.com/bartei/drdro-firmware-f4/commit/b4c9366c0fed076b46b141e007f0c7bb6273c6d1))

- **sim**: Copy sample drawings into the Pi copy's HOME
  ([`ef828f4`](https://github.com/bartei/drdro-firmware-f4/commit/ef828f46b75595b417568cf1cfd17d7263e69e85))

- **sim**: Host firmware protocol and board state in native library
  ([`bae8753`](https://github.com/bartei/drdro-firmware-f4/commit/bae8753035f7248a978af1249e86b874b976a4a8))

- **sim**: Jog the panel axes with the arrow and page keys
  ([`22d0dbe`](https://github.com/bartei/drdro-firmware-f4/commit/22d0dbe791b436d3a032ac31e8c1b60ecb73640d))

- **sim**: Put a tailstock on lathe input 2
  ([`47ea7f1`](https://github.com/bartei/drdro-firmware-f4/commit/47ea7f127ece761e05f82e3cd252c48e2dc03f30))

- **sim**: Reverse one encoder per machine and add --pi-blank
  ([`8309abb`](https://github.com/bartei/drdro-firmware-f4/commit/8309abb4f1154378259a7e4e9d2b48363c3d5142))

- **sim**: Run the firmware's step ISR and tasks for servo output
  ([`18e45f6`](https://github.com/bartei/drdro-firmware-f4/commit/18e45f6e076ac0eaaae2f61c97aecf294fd2d38b))

- **sim**: Serve scripted mill and lathe encoders with ramped spindle over TCP
  ([`b8a9632`](https://github.com/bartei/drdro-firmware-f4/commit/b8a9632f17d14e372f6e5c04cae404fdeb52b626))

- **sim**: Update the panel's poll count once a second
  ([`7753c91`](https://github.com/bartei/drdro-firmware-f4/commit/7753c91c4ce0a4fe1b8284ae7dcfdfc7a992a92b))

- **spindle**: Add an explicit run request with a mock output
  ([`110205a`](https://github.com/bartei/drdro-firmware-f4/commit/110205a22f736c74f2c4eee100cc308cc1eccd0d))

### Testing

- **matrix**: Add host-side ratio matrix reference vectors
  ([`72c99cb`](https://github.com/bartei/drdro-firmware-f4/commit/72c99cb06a932e9040fd8583b3a18ee7158eb7c1))

- **matrix**: Let the disabled-cell carry check fail
  ([`d11fbf1`](https://github.com/bartei/drdro-firmware-f4/commit/d11fbf1cc847b0171ae8e0354b496bd92891e5c5))

- **native**: Supply clock and scheduler mocks in all integrated suites
  ([`2549c06`](https://github.com/bartei/drdro-firmware-f4/commit/2549c06e25075d716ac3edafbb01116575d18701))

- **ramps**: Cover negative carry across steady and changed divisors
  ([`3f9133a`](https://github.com/bartei/drdro-firmware-f4/commit/3f9133a690665bc3bcac597a8b392bb8810ad6e5))

- **settings**: Cover loading a stored zero sync divisor
  ([`afccc43`](https://github.com/bartei/drdro-firmware-f4/commit/afccc43bc25a8bc8e903bfea923960f73b12a7df))

- **sim**: Check servo output through the firmware, the panel and the Pi
  ([`fa2abe0`](https://github.com/bartei/drdro-firmware-f4/commit/fa2abe0ca8f32e88dcc01f8c07ef7efbc2ae8707))

- **sim**: Cover the model, panel and real Pi GUI
  ([`4a2dbfa`](https://github.com/bartei/drdro-firmware-f4/commit/4a2dbfae8d94553ec3c38195e17d5b13ce0d4d21))

- **sim**: Keep panel Kivy settings out of the Pi GUI test
  ([`fd36fee`](https://github.com/bartei/drdro-firmware-f4/commit/fd36feea56664d43f8be0f010b05db2a4da6312e))


## v0.7.1 (2026-08-17)


## v0.7.1-beta.1 (2026-08-17)

### Bug Fixes

- **ramps**: Report scale speed in steps/s (was 2.5x too high)
  ([`8e8be85`](https://github.com/bartei/drdro-firmware-f4/commit/8e8be85e05c19d64a4e81d717b99b3818522996a))


## v0.7.0 (2026-07-17)

### Features

- **ramps**: Mirror step pulses on SPARE_2 for defective board run
  ([`5fcf3ee`](https://github.com/bartei/drdro-firmware-f4/commit/5fcf3ee74c6e1f0ad5f86198200ecaa9a12d5508))


## v0.6.1 (2026-07-14)

### Bug Fixes

- Update devcontainer
  ([`0a17186`](https://github.com/bartei/drdro-firmware-f4/commit/0a1718604e25d50a7894c828353c9d86d8844b70))

### Continuous Integration

- Add mock static content deploy pipeline
  ([`f9fd76a`](https://github.com/bartei/drdro-firmware-f4/commit/f9fd76a0bfdd5d2eb00caaffd9e431e18c02f03a))

- Remove static content deploy pipeline
  ([`0e2be87`](https://github.com/bartei/drdro-firmware-f4/commit/0e2be87229c4002c7a5bb1e6ce55f19170a1eb48))


## v0.6.0 (2026-07-02)

### Continuous Integration

- Semantic-release — dev betas, main stables, changelog + release notes
  ([`4fa25cc`](https://github.com/bartei/drdro-firmware-f4/commit/4fa25cc6a00c5bb4872e3c7acf7befd9e4ab0a88))

### Features

- **scales**: Per-scale encoder input filter (scales.filt, TIM ICxF 0-15)
  ([`5548d8c`](https://github.com/bartei/drdro-firmware-f4/commit/5548d8c39176a2e619f6d5db6e651fdbe9a8c0d9))


## v0.5.2 (2026-07-01)

### Testing

- Remove diag.test scratch variable
  ([`6a73d29`](https://github.com/bartei/drdro-firmware-f4/commit/6a73d29936d4ae8cb9a584e43cfe866218d3e7cf))


## v0.5.1 (2026-07-01)

### Testing

- Add diag.test scratch variable to validate append-only settings
  ([`8627767`](https://github.com/bartei/drdro-firmware-f4/commit/8627767562453e904e0892f9f5727977d2b5d2f5))


## v0.5.0 (2026-06-30)

### Features

- Forward-compatible settings + persisted indexing feedrate (servo.idx)
  ([`5dac543`](https://github.com/bartei/drdro-firmware-f4/commit/5dac543220a9fd65ff5d6502802cc1912e315cb8))


## v0.4.4 (2026-06-30)

### Documentation

- Relicense to GPL-3.0-or-later
  ([`d9b2ab3`](https://github.com/bartei/drdro-firmware-f4/commit/d9b2ab33616ad5565b2c10007ceb3eb0e021c779))


## v0.4.3 (2026-06-30)

### Features

- **protocol**: Add servo.tgt + servo.mode to sta
  ([`0a1e6b3`](https://github.com/bartei/drdro-firmware-f4/commit/0a1e6b33baba4f514b7c035e7c131c3ba4d8fbcd))


## v0.4.2 (2026-06-29)

### Documentation

- Rewrite README (dual-bank, tooling, CLI); move docs into docs/; drop stale CubeMX files
  ([`b05c350`](https://github.com/bartei/drdro-firmware-f4/commit/b05c3501910c89cea67faf62506275216ee675d7))


## v0.4.1 (2026-06-29)

### Documentation

- Tidy bootloader_todo into terse one-liners; move IAP design (DB1-DB4, gotchas) into
  dualbank_design; reflect current state
  ([`798801f`](https://github.com/bartei/drdro-firmware-f4/commit/798801fcbb90060b14407ae5cb25ef8a58cbe967))


## v0.4.0 (2026-06-29)

### Features

- Rollback command on both CLIs; mark dual-bank tracker complete
  ([`d5f3bd3`](https://github.com/bartei/drdro-firmware-f4/commit/d5f3bd366e857a1f67140acf05f5af82625910d9))


## v0.3.0 (2026-06-29)

### Features

- App jumps to bootloader (BOOT0-safe); HARDWARE.md; release asset names
  ([`927fda1`](https://github.com/bartei/drdro-firmware-f4/commit/927fda126eb02951af543e04d70d030311c66a06))


## v0.2.3 (2026-06-29)

### Features

- **bootloader**: D2 hardening — RAM motion ISR, ping-pong settings, bank CRC32
  ([`770ff23`](https://github.com/bartei/drdro-firmware-f4/commit/770ff232c7f01d44aa162d57286fd88200b86a21))


## v0.2.2 (2026-06-29)

### Chores

- Split into app/ + bootloader/ sibling projects
  ([`3027be0`](https://github.com/bartei/drdro-firmware-f4/commit/3027be081f4c9a21466f1934a976799cf0f6dcb7))

### Documentation

- Mark protocol Phase 5 verified; sync migration + bootloader trackers
  ([`256073f`](https://github.com/bartei/drdro-firmware-f4/commit/256073fb7f783b057d37d9a8724756d7575b62be))

- **resume**: Update handoff header — branch, layout, next step (B3)
  ([`d425492`](https://github.com/bartei/drdro-firmware-f4/commit/d425492967aa1e3d7df21c1aecf758d39d741b8e))

### Features

- **bootloader**: Dual-bank A/B updates, CLIs, persistent settings, factory image
  ([`d7ff7b5`](https://github.com/bartei/drdro-firmware-f4/commit/d7ff7b5d6fd751e549a978b52c5fc5882b7e376a))

- **bootloader**: IAP groundwork — app relocation, update command, bootloader (B0-B2)
  ([`075d1a3`](https://github.com/bartei/drdro-firmware-f4/commit/075d1a35fe3425f99e73ad94c99b7d850e1767ac))


## v0.2.1 (2026-06-29)

### Bug Fixes

- **protocol**: Correct USART1 baud and RS485 TX turnaround
  ([`bd90460`](https://github.com/bartei/drdro-firmware-f4/commit/bd9046049241e12811b4d5da34e12035b9f542f3))


## v0.2.0 (2026-06-29)

### Features

- VS Code dev container for PlatformIO/STM32 + README refresh
  ([`8e007b8`](https://github.com/bartei/drdro-firmware-f4/commit/8e007b80d5a101bad747523de06639533057f559))


## v0.1.2 (2026-06-29)

### Continuous Integration

- Restrict GITHUB_TOKEN permissions in CI workflow
  ([`df62806`](https://github.com/bartei/drdro-firmware-f4/commit/df62806b95bfc9d91da6c3b8537d1c31d81211b3))


## v0.1.1 (2026-06-29)

### Continuous Integration

- Emit firmware.hex as a build/release artifact
  ([`0c2ea38`](https://github.com/bartei/drdro-firmware-f4/commit/0c2ea3870701dba2da50bf5a1133a484381b9254))


## v0.1.0 (2026-06-29)

- Initial Release
