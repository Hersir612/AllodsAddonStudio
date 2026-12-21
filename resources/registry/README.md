# Allods Open Addons registry resources

The schema and the default manifest are unmodified copies from the
[registry](https://github.com/Allods-Open-Addons/registry) under the bundled MIT license.
The source Git revision (SHA-256) is
`97509d945488dc196e02b5ae6ddba455690c1a91861e2067e7ade8a1c34f7b17`.

- `schemas/1.0.0/addon-manifest.schema.json`
- `examples/minimal/addon-manifest.json`
- `LICENSE`

When updating the schema, review the supported validation keywords in
`src/app/manifest.cpp` and run the `manifest` and `cli_addon_workflow`
CTest suites. Linux packaging also runs the CLI suite against the executable
before assembling the bundle (requires Python 3.9+). It checks ZIP and PAK
releases, including both GPL `or-later` IDs, and rejects unknown licenses.

The archive policy follows [registry PR 40](https://github.com/Allods-Open-Addons/registry/pull/40),
checked at `0d8238511ebbedba5ff1e33aa60d622a87e974d986cfa18522c684ce6fc1c664`.
It permits converted FMOD event projects and sound banks in ZIP and PAK packages.
The schema, example and license at that revision are byte-identical to the files above.
