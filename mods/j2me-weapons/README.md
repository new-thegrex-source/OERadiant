# Extra weapons for OE2 J2ME v481

In OERadiant, open the v481 JAR and choose **Edit → J2ME weapons**. Create up to four extra weapons with separate names and combat stats. The chosen base weapon supplies the animations, sounds and attack behaviour. Save the JAR, then use **Entity → Place custom weapon** or right-click a walkable cell in the top-down view. Each new weapon can have one pickup. Pickups can be moved with the sprite gizmo after they are placed.

The Java patch adds player slots 11–14 and stores their stats after the stock combat records. The inventory mask and equipped slot use the game's original save fields. A pickup stores a level and a packed sprite index, so editing geometry or moving the sprite preserves the binding.

The application embeds `oe2-v481.owd`, a binary delta checked against the input game classes. To rebuild it with your own v481 JAR, use JDK 8, JDK 6 and Java ME SDK 3.0. `build_runtime.py --help` lists the toolchain options.

```powershell
python build_runtime.py game-v481.jar verified
python build_delta.py game-v481.jar verified oe2-v481.owd
```
