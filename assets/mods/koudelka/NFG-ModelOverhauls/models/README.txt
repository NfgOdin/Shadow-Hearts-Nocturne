Drop your high-poly .glb models from Meshy.ai or Blender right here as:

  koudelka.glb
  edward.glb
  james.glb

Use one, two or all three. Anyone without a file keeps the original model.

Requirements:
- Enable Experimental / Beta Features, Direct3D 11 Hardware Renderer, and [BETA] PGXP Subpixel Precision
  in Launcher Settings -> Graphics or in-game F1 -> Settings -> Graphics.
- Enable NFG Model Overhauls in the launcher under Mods & Packs -> Mods, or in game under F1 -> [BETA] Gameplay Mods.

Coming from the older KoudelkaModelSwap mod? Copy your .glb files here and turn the old mod off.

Tips:
- Export as .glb (glTF 2.0 binary) with textures embedded (Albedo + Normal supported automatically).
- If you enabled Auto-Rig in Meshy.ai (or rigged with Mixamo / Blender), Nocturne automatically
  detects your skeleton and prints bone diagnostics to stderr/mods.log on launch.
- Want to verify if your .glb exported with a valid rig even if Meshy's web preview is down?
  Run:
    tools\portable\python\python.exe scripts\inspect_glb.py path\to\koudelka.glb
