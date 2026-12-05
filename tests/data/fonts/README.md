# Test fonts (test data only)

Small fonts for the font reader's tests (`ek/text/ek_ttf.h`), each for the parts of the format it exercises. All come
unmodified from HarfBuzz's test suite (https://github.com/harfbuzz/harfbuzz, `main`, 2026-12-02); some files are
renamed. Their licences are the fonts' own, as their name tables state. Never shipped with the engine.

| File | What it tests | Origin (under `test/`) | Copyright, licence | sha256 |
| ---- | ------------- | ---------------------- | ------------------ | ------ |
| `AdobeBlank2.ttf` | cmap format 13 | `shape/data/in-house/fonts/AdobeBlank2.ttf` | Adobe, OFL 1.1 | `141f3b2d3145a97758c3aa461a304b4fe2782f6ab86f28f0f1fa21ccfc61ffec` |
| `AdobeVFPrototype-Subset.otf` | CFF2 blends, HVAR, cmap format 6 | `api/fonts/AdobeVFPrototype-Subset.otf` | Adobe, OFL 1.1 | `0f7e3b59c2c44ba3683bd636b4f24541ec405f9132b4d37eef1baa78ebb559db` |
| `AdobeVFPrototype_vsindex.otf` | CFF2 `vsindex`, avar, MVAR | `api/fonts/AdobeVFPrototype_vsindex.otf` | Adobe, OFL 1.1 | `97e555f788bc1b405b1ee3e9e21d331108d36669a68e6087f17f0ba67798103e` |
| `base.ttf` | CFF, cmap format 14 (variation sequences) | `api/fonts/base.ttf` | Adobe, OFL 1.1 | `8440df3446a0724e2498ba62980d55ad0b0ad5e568cdc0ad4efd85c7f8d4b455` |
| `cff1_flex.otf` | CFF flex operators | `api/fonts/cff1_flex.otf` | Adobe, OFL 1.1 | `5ca9c999cadd86c053ba92204b4bab4fe049656ae346f906e8a003c06af034e5` |
| `Mplus1p-Regular.660E.ttf` | cmap format 12 | `api/fonts/Mplus1p-Regular.660E.ttf` | The M+ Project Authors, OFL 1.1 | `318fe29801b73c6a924ca0913a9bfec2f1863350fe274e1beeb99f934ecd77f0` |
| `Roboto-Regular.abcAE.ttf` | a composite glyph | `api/fonts/Roboto-Regular.abcAE.ttf` | Google, Apache 2.0 | `74790f79cf395879b9ea58d64ce8124898299f0554cebd39d43d02714c655325` |
| `SourceSansVariable-Roman.anchor.ttf` | gvar, HVAR, MVAR, avar, point-matched components | `api/fonts/SourceSansVariable-Roman.anchor.ttf` | Adobe, OFL 1.1 | `2ecb9d66be4ab48a9fad68d7c76bff7dca55d201a9b6c9b5864ee300d45b41b6` |
| `SourceSansVariable-Roman-nohvar.ttf` | gvar without HVAR (metrics from phantom points) | `api/fonts/SourceSansVariable-Roman-nohvar-41,C1.ttf` | Adobe, OFL 1.1 | `074e47cfb330c4b397b39b7ce4a66d4c87a73f50ac40fdd43584c90929803416` |
| `TestGVARFour.ttf` | gvar: intermediate regions, private point numbers (inferred deltas), HVAR | `api/fonts/TestGVARFour.ttf` | Unicode, Inc., OFL 1.1 | `a749ef97d87e7bb6ab211e1e9ac262c8ab9bb0fb7e2cb7b2e9647dc78fe5676f` |
| `TTC.ttc` | font collections | `shape/data/in-house/fonts/TTC.ttc` | FontTools, MIT | `a8521588045ed5f1f8b07eecaac06ed3186c644655bfac00dd4507cd316fbdc5` |

The SIL Open Font License 1.1: https://openfontlicense.org. Source Sans and Source Code carry Reserved Font Names:
these copies are Adobe's subsets as HarfBuzz publishes them, not modified here.
