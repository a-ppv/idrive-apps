# cluster-layouts-demo

An example custom cluster that hosts the phone's map in map layouts of its
own (waze-on-cluster README.md, "Map layouts"):

- `cluster-map-layouts.json` declares `cluster-layouts-demo/wide`
  (1632x720) and `cluster-layouts-demo/center` (960x720);
- `demo.js` registers `cluster-layouts-demo/split` (1280x720) at runtime
  through `cluster_map_layouts.js`, draws a background on the panel and
  hosts the map there, switching between the three and `woc/map` every 10 s
  by sending its host again with another `layout`.

It is a tool (`component.json`) that requires the Maps on cluster tool and
cluster-render releases with map layouts. Pack it as a tool kit with a
catalog beside it (which carries its requirements and lets the Store remove
it), and install it from a USB stick through the Store:

```sh
node release/tool_artifact.js native/waze-on-cluster/examples/cluster-layouts-demo --out /tmp/demo --catalog
# with an mgu-store checkout:
node deploy/mgu-install.js usb-repo /Volumes/STICK /tmp/demo
```

The Store lists it from the stick; installing it (its requirements first) brings its two
layouts into Maps on cluster's catalogue, and removing it takes them away.
To run it on a test unit, as root:

```sh
node /var/opt/cluster-layouts-demo/current/demo.js [--every-ms 10000]
```

The phone gets the new layouts at its next connection; until then the
render crops them from the whole panel.

MPL-2.0 (`../../LICENSES/MPL-2.0.txt`).
