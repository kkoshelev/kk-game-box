# Contributing to KK Game Box

Thank you for your interest in contributing to **KK Game Box**!

## 1. Licensing & Contributor License Agreement (CLA)

- **Project License:** All original KK Game Box code, scripts, documentation, and original artwork in this repository are licensed under the **GNU Affero General Public License v3.0 only (`AGPL-3.0-only`)** — see [LICENSE](LICENSE).
- **Third-Party Components:** Third-party assets and linked libraries retain their **original licenses** — see [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).
- **CLA Required:** To keep licensing consistent and retain the ability to maintain, enforce, or dual-license the project cleanly, all contributors must sign our [Individual Contributor License Agreement (CLA)](CLA.md) before a pull request can be merged.
  - When you open your first pull request, the automated CLA check will comment with a link to [CLA.md](CLA.md).
  - Review it and reply with:
    ```text
    I have read the CLA Document and I hereby sign the CLA
    ```
  - You only need to sign once; future PRs are verified automatically.

## 2. Third-Party Code & Asset Rules

To keep the repository legally clean for everyone:

- **Do not include copyrighted game assets:** Never commit ROMs, BIOS files, console firmware, scraped game box art/videos, or trademarked console logos.
- **Do not commit secrets:** Never commit Wi-Fi passwords, Moonlight `key.pem`/`client.p12`, SSH keys, Bearer tokens, or personal hostnames/IPs. Use `config.example.json` placeholders or out-of-tree provisioning (`tools/provision-sd.sh`).
- **Flag any third-party code or assets explicitly:** If a PR introduces or updates any third-party library, font, icon, or snippet, note its exact upstream source and license in the PR description and update [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md). Do **not** paste third-party code under a license incompatible with `AGPL-3.0-only` (or without retaining its original copyright notice and license text).

## 3. Development & Testing

Before opening a pull request, please verify:

1. Clean native Release build with zero compiler warnings:
   ```bash
   cmake -B build -DCMAKE_BUILD_TYPE=Release
   cmake --build build -j
   ```
2. Interactive desktop preview works in both Wide (`960x544`) and Compact (`640x480`) layouts:
   ```bash
   ./build/kk-game-box --demo --width 960 --height 544 --model "Anbernic RG503"
   ./build/kk-game-box --demo --width 640 --height 480 --model "Anbernic RG351V"
   ```
3. Any configuration changes keep `config.example.json` valid against `docs/config.schema.json`.
4. Read [AGENTS.md](AGENTS.md) for codebase architecture, UI layout rules, and hardware constraints.
