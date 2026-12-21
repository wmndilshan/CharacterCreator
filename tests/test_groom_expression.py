#!/usr/bin/env python3
"""Groom expressions and strand counts, end to end against the real editor through the bridge's typed commands:
  * groom.expression.check: valid expressions preview over sample strands; invalid ones fail with a position
  * description / modifier attributes take general expressions (root_v, value, noise, region_id); the groom rebuilds,
    the text round-trips through groom.state and save / load; invalid text is refused and changes nothing
  * a non-finite expression result is reported in the build warnings (the plain value is used, not hidden)
  * the default point budget keeps every requested strand of long_curly (no silent budget drop)
  * count works before any generate (eligible area from the surface), requested / generated / kept are reported apart,
    and a point budget that drops strands is reported
-> artifacts/tests/groom_expression/report.json + captures
"""
import json, os, shutil, sys, time
sys.path.insert(0, os.path.dirname(__file__))
import safe_paths
from bridge_inventory import launch
from bridge_client import BridgeError

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "artifacts/tests/groom_expression")
checks, res = [], {}


def check(name, ok, detail=None):
    checks.append({"name": name, "pass": bool(ok), "detail": detail})
    print(("ok   " if ok else "FAIL ") + name + ("" if ok else "  " + json.dumps(detail, default=str)[:500]), flush=True)


def main():
    safe_paths.reset_output_dir(OUT, "test_groom_expression", default=True)
    os.makedirs(OUT, exist_ok=True)
    p, b = launch(OUT)
    b.s.settimeout(600)

    def idle(timeout=300):
        t0 = time.time()
        while time.time() - t0 < timeout:
            if not b.call("studio.get_state")["state"]["hair"]["busy"]:
                return
            time.sleep(0.25)

    g = lambda op, **args: b.call("cmd.apply", op=op, args=args)

    def refused(op, code, **args):
        try:
            g(op, **args)
            return None
        except BridgeError as e:
            return str(e) if code in str(e) else "WRONG:" + str(e)

    def head(st):
        return next(d for d in st["descriptions"] if d["kind"] == "scalp")

    try:
        b.call("session.open", client="groom-expression", lock_input=True)
        b.call("studio.wait_for_idle", timeout_ms=180000)
        b.call("studio.click_control", selector={"label": "Character", "panel": "FBWorkspaces"})
        g("groom.begin", **{"from": "style", "style": "long_curly", "reset": True})
        idle()
        st0 = g("groom.state")
        hd = head(st0)
        res["start"] = {"desc": hd["name"], "max_strands": hd["max_strands"], "build": st0.get("build")}

        # ---- count: the default point budget keeps every requested strand
        bd = st0.get("build", {})
        check("long_curly keeps every requested strand at the default point budget (no silent budget drop)",
              bd.get("budget_dropped") == 0 and bd.get("strands", 0) >= 0.97 * hd["max_strands"], {"build": bd, "max_strands": hd["max_strands"]})

        # ---- check: valid and invalid
        r = g("groom.expression.check", key="length_scale", text="lerp(0.6, 1.0, root_v)")["expression"]
        res["check_valid"] = r
        check("expression check previews a valid expression (lerp over root_v spans 0.6..1.0)",
              r["valid"] and r["varies"] and abs(r["min"] - 0.6) < 0.05 and abs(r["max"] - 1.0) < 0.05 and r["non_finite"] == 0, r)
        r = g("groom.expression.check", key="width_mm", text="value * rand(0.8, 1.2)", value=0.07)["expression"]
        check("expression check reads value (0.07 * rand(0.8, 1.2))", 0.055 < r["min"] < 0.06 and 0.08 < r["max"] < 0.085, r)
        e = refused("groom.expression.check", "INVALID_EXPRESSION", key="clump", text="rand(1)")
        check("expression check refuses invalid text with its position", e and "rand() takes 2" in e and "at character" in e, e)
        e = refused("groom.expression.check", "INVALID_ARGUMENTS", key="density", text="1")
        check("expression check refuses an attribute that takes no expression", e and not e.startswith("WRONG"), e)

        # ---- description attribute: a general expression rebuilds the groom
        b.call("cmd.camera", view="face", yaw=-35.0)
        time.sleep(1.5)
        b.call("studio.capture_viewport", name="before_expr")
        g("groom.description.set", description=hd["name"], values={"length_scale": "lerp(0.55, 1.0, smoothstep(0.15, 0.7, root_v))"})
        idle()
        st1 = g("groom.state")
        h1 = head(st1)
        res["after_length_expr"] = {"length_scale": h1["length_scale"], "build": st1.get("build"), "warnings": st1.get("warnings")}
        check("length_scale accepts a general expression and the state shows its text",
              h1["length_scale"] == "lerp(0.55, 1.0, smoothstep(0.15, 0.7, root_v))", h1["length_scale"])
        check("the groom rebuilt with the expression (same strand count, fewer points: shorter nape)",
              st1["build"]["strands"] == st0["build"]["strands"] and st1["build"]["points"] < st0["build"]["points"],
              {"before": st0["build"], "after": st1["build"]})
        time.sleep(1.5)
        b.call("studio.capture_viewport", name="after_length_expr")

        # ---- invalid description text: refused, nothing changes
        e = refused("groom.description.set", "INVALID_EXPRESSION", description=hd["name"], values={"width_mm": "value * foo(2)"})
        st2 = g("groom.state")
        check("invalid expression refused with its reason; the description is unchanged",
              e and "unknown function 'foo'" in e and head(st2)["width_mm"] == h1["width_mm"], {"error": e, "width_mm": head(st2)["width_mm"]})

        # ---- modifier attribute expression
        mods = [m for m in h1["modifiers"] if m["type"] == "curl"]
        if mods:
            m = mods[0]
            g("groom.modifier.set", description=hd["name"], name=m["name"], values={"radius_mm": "value * rand(0.7, 1.3)"})
            idle()
            st3 = g("groom.state")
            m3 = next(x for x in head(st3)["modifiers"] if x["name"] == m["name"])
            check("a modifier attribute takes an expression reading value", m3.get("radius_mm") == "value * rand(0.7, 1.3)", m3)
        else:
            check("long_curly has a curl modifier to exercise", False, h1["modifiers"])

        # ---- non-finite per strand: reported in the build warnings
        g("groom.description.set", description=hd["name"], values={"width_mm": "1 / (root_v - root_v)"})
        idle()
        st4 = g("groom.state")
        warn = [w for w in st4.get("warnings", []) if "no finite value" in w]
        check("a non-finite expression is reported in the build warnings (plain value used)", len(warn) == 1 and "width_mm" in warn[0], st4.get("warnings"))
        g("groom.description.set", description=hd["name"], values={"width_mm": "value * (0.7 + 0.6 * noise(root_u * 10, root_v * 10))"})
        idle()
        st5 = g("groom.state")
        check("a valid width expression clears that warning", not any("no finite value" in w for w in st5.get("warnings", [])), st5.get("warnings"))

        # ---- save / load keeps the expressions
        g("groom.save", name="expr_roundtrip")
        g("groom.begin", **{"from": "style", "style": "long_straight_layered", "reset": True})
        idle()
        g("groom.load", name="expr_roundtrip")
        idle()
        st6 = g("groom.state")
        h6 = head(st6)
        check("save / load round-trips the expressions", h6["length_scale"] == h1["length_scale"] and isinstance(h6["width_mm"], str) and "noise" in h6["width_mm"],
              {"length_scale": h6["length_scale"], "width_mm": h6["width_mm"]})
        time.sleep(1.5)
        b.call("studio.capture_viewport", name="after_reload")
        res["final"] = {"build": st6.get("build"), "warnings": st6.get("warnings")}

        # ---- count before any generate: area computed from the surface, diagnostics, never changed silently
        g("groom.description.add", kind="scalp", name="Count_desc", regenerate=False)
        r = g("groom.description.set", description="Count_desc", values={"count": 12000}, regenerate=False)
        cd = r.get("count_diagnostics", {})
        res["count_fresh"] = cd
        check("count works on a description that was never generated (eligible area from the surface)",
              cd.get("area_cm2", 0) > 100 and abs(cd.get("expected_strands", 0) - 12000) <= 12 and cd.get("max_strands", 0) >= 12000, cd)
        g("groom.description.remove", name="Count_desc", regenerate=False)
        # on the head: the requested count is generated and kept; the state separates requested / generated / kept
        r = g("groom.description.set", description=hd["name"], values={"count": 45000})
        cd = r.get("count_diagnostics", {})
        idle()
        st7 = g("groom.state")
        bt = head(st7).get("built", {})
        res["count_head"] = {"diag": cd, "built": bt}
        check("a requested count of 45000 is generated and kept (requested / generated / kept reported apart)",
              abs(bt.get("requested", 0) - 45000) <= 45 and bt.get("strands") == min(bt.get("requested", 0), head(st7)["max_strands"]) and
              bt.get("kept") == bt.get("strands") and bt.get("dropped_by_point_budget") == 0 and not cd.get("notes"), {"diag": cd, "built": bt})
        g("groom.settings", values={"point_budget": 1000000})
        r = g("groom.description.set", description=hd["name"], values={"count": 45000}, regenerate=False)
        cd = r.get("count_diagnostics", {})
        check("count warns when the point budget would drop strands", any("point budget" in n for n in cd.get("notes", [])), cd)
        idle()
        st8 = g("groom.state")
        bt = head(st8).get("built", {})
        check("the point budget drop shows as dropped_by_point_budget and a warning",
              bt.get("dropped_by_point_budget", 0) > 0 and bt.get("kept", 0) < bt.get("strands", 0) and
              any("point budget: kept" in w for w in st8.get("warnings", [])), {"built": bt, "warnings": st8.get("warnings")})
    except Exception as e:
        check("no exception", False, repr(e))
    finally:
        try:
            b.call("session.close")
        except Exception:
            pass
        p.terminate()
    rep = {"checks": checks, "results": res, "passed": sum(c["pass"] for c in checks), "total": len(checks)}
    with open(os.path.join(OUT, "report.json"), "w") as f:
        json.dump(rep, f, indent=2, default=str)
    print(f"{'PASS' if rep['passed'] == rep['total'] else 'FAIL'} {rep['passed']}/{rep['total']}")
    return 0 if rep["passed"] == rep["total"] else 1


if __name__ == "__main__":
    sys.exit(main())
