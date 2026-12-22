# Licensing and distribution

iSpentIt is released under the [Unlicense](../LICENSE). Third-party components keep their own terms.

## Dependencies

Qt, SQLCipher, and PCRE2 keep their own notices. Package the texts for the
versions actually shipped. An iSpentIt license cannot erase them. Prefer
LGPL-available Qt modules and dynamic linking, and meet the notice and
relinking obligations when distributing. Avoid GPL-only Qt modules.

## Microsoft Store and Mac App Store decision

On 2026-12-22, the owner and Codex agreed to keep iSpentIt under the
Unlicense and use Qt under [LGPLv3 §4(d)(0)](../third_party/notices/LGPL-3.0-only.txt)
for both desktop stores. We accept a documented way to rebuild and run
iSpentIt with modified Qt outside the store. Users need not be able to
replace Qt inside the signed store copy. A separate object archive is
unnecessary when the complete source is sufficient to relink.

For each release, point users from the store listing and About to the
matching iSpentIt and Qt sources, including any patches, build scripts and
instructions. Verify that users can rebuild, install and run the modified
app without our signing credentials. Keep the offline notices and check
that the applicable store terms preserve LGPL rights, including modification
and reverse engineering to debug those modifications.

This settles the project's approach. Revisit it only if a concrete license,
store term or technical constraint calls it into question. Other free Qt
apps in a store do not establish which license they use.

## About

About shows the application identity and version, **© 2026 Stefan Wessels**,
and offline third-party notices. **License and terms** names the Unlicense,
summarizes its permissions, and refers to [LICENSE](../LICENSE) for the full
terms. Notices must work without a network.
Selecting another component opens its notice at the top.

## Packaging

See [platform packaging](../packaging/README.md) for build, signing,
notarization, file associations and deployment requirements. Publication
requires explicit owner approval.
