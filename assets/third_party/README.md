# Third-party scanned heads (not redistributable)

- `scanstore_female_head/`: the free female head scan from 3D Scan Store (https://www.3dscanstore.com, free head
  download; personal and non-commercial use). The scan-detail bake (`pipeline/scan_wrap.py` and
  `pipeline/scan_detail_bake.py`) uses its 8K albedo, normal, roughness and specular maps for skin micro-detail.
  Unzip the download here, keeping its `OBJ/` and `Textures/JPG/` folders, then register it once:
  `python3 pipeline/scan_wrap.py prepare`.
- `lee_perry_smith/`: the Lee Perry-Smith head scan (CC BY 3.0, Infinite Realities), kept as a reference.

Without the scan, photo builds skip the micro-detail step and keep the photo-only skin.
