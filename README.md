# xDev-RDD

A `C` library for DBF databases with an xBase-style API: DBF tables, DBT memo fields and NTX indexes. Text is UTF-8, and index keys sort by a collation computed from the Unicode Character Database.

## Platforms
- [x] Windows
- [x] Linux
- [x] macOS

## Building

```sh
make
make install
make -C example
make -C tests
```

## Documentation

## License

GPL-3.0 (`LICENSE`) with a linking exception (`LICENSE-EXCEPTION`). Unicode data used for the collation:
Unicode License V3 (`src/LICENSE-Unicode.txt`).
