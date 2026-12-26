// Offline: every tool schema must be provider-portable (no tuple `items` arrays, object at the root, wire-safe names)
import test from "node:test";
import assert from "node:assert/strict";
import { ALL_TOOLS } from "../src/tools/catalog.js";
import { routeGroups, toolSpecs } from "../src/tools/registry.js";

test("tool specs are portable JSON Schema", () => {
  const specs = toolSpecs(ALL_TOOLS);
  const bad: string[] = [];
  const walk = (n: unknown, path: string) => {
    if (Array.isArray(n)) { n.forEach((x, i) => walk(x, `${path}[${i}]`)); return; }
    if (!n || typeof n !== "object") return;
    const o = n as Record<string, unknown>;
    if (Array.isArray(o.items)) bad.push(`${path}.items is an array`);
    if ("$schema" in o || "$ref" in o) bad.push(`${path} has $schema/$ref`);
    for (const [k, v] of Object.entries(o)) if (k !== "enum") walk(v, `${path}.${k}`);
  };
  for (const s of specs) {
    assert.match(s.function.name, /^[a-zA-Z0-9_-]{1,64}$/);
    assert.equal((s.function.parameters as any).type, "object", s.function.name);
    walk(s.function.parameters, s.function.name);
  }
  assert.deepEqual(bad, []);
  assert.equal(specs.length, ALL_TOOLS.length);
  for (const nm of ["motion.inspect_graph", "motion.edit_graph", "motion.set_param", "motion.adjust", "motion.build_sequence"]) {
    assert.ok(ALL_TOOLS.some((t) => t.name === nm), `missing ${nm}`);
  }
  const g = routeGroups("adjust arm energy and build a mandiya dance sequence in the motion graph");
  assert.ok(g.includes("body"), "motion graph prompt should route to body tool group");
});

test("detail tools exist and are routed from plain requests", () => {
  for (const nm of ["face.eye_motion", "face.eyelashes", "face.smile_style", "face.list_markers", "face.edit_marker", "body.hands", "body.feet", "body.nails",
    "garment.set_fabric_look", "garment.fabric_state", "groom.tint", "render.height_ruler", "render.focus_limb"]) {
    assert.equal(ALL_TOOLS.filter((t) => t.name === nm).length, 1, nm);
  }
  assert.equal(new Set(ALL_TOOLS.map((t) => t.name)).size, ALL_TOOLS.length, "tool names are unique");
  const want: [string, string][] = [["longer lashes with more curl", "character"], ["make a fist with the left hand", "body"], ["paint the toenails red", "body"],
    ["give the teeth a small gap", "character"], ["turn the jeans into satin", "garment"], ["add a red streak to the hair", "groom"]];
  for (const [ask, group] of want) assert.ok(routeGroups(ask).includes(group), `${ask} -> ${group}`);
});
