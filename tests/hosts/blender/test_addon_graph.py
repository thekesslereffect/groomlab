# SPDX-License-Identifier: Apache-2.0
"""The add-on's Graph Editor (graph_tree.py, graph_editor.py) in a headless Blender: a groom's graph as
a "GroomLab Graph" node tree equal to the helper's (nodes, typed ports, links, positions); nodes
added, linked, unlinked, renamed, muted and deleted in the tree go to the helper and the hair; a
link the graph refuses goes away; params set on the nodes (scene units in, centimeters in the
helper) and from the 3D view's panel; ramps through Blender's curve widget; presets applied and
inserted (a Compound with its exposed params); positions kept through rebuilds and undo, and saved
in the .groom where Maya's editor reads them ("ui": {"x", "y"}, y down); the graph's pins as
reroutes and back (a bundle, a reroute put on a link, moved, fed from another output, refused, left
with no link out); View and Set as Output;
an outdated node upgraded (groomlab-helper-testhooks: TestCApiLift at version 2)."""

import importlib
import json
import os
import sys
import unittest

import bpy

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import blender_util as bu  # noqa: E402

pkg, m = bu.enable()
groom, graph, process, units = m["groom"], m["graph"], m["process"], m["units"]
gt = importlib.import_module(bu.MODULE + ".graph_tree")
ge = importlib.import_module(bu.MODULE + ".graph_editor")
gu = importlib.import_module(bu.MODULE + ".graph_ui")


class PanelLayout(bu.FakeLayout):
    """FakeLayout with what the Graph Editor's panel also draws."""

    scale_y = 1.0

    def _sub(self, *args, **kwargs):
        return PanelLayout(self.log)

    row = column = box = split = _sub

    def template_curve_mapping(self, data, name, **kwargs):
        self.log.append(("curve", data.name))

    def context_string_set(self, name, value):
        self.log.append(("context", name, value))

    def operator(self, idname, **kwargs):
        props = bu.FakeLayout.operator(self, idname, **kwargs)
        self.log.append(("button", idname, kwargs.get("text"), kwargs.get("depress", False), props))
        return props

    def menu(self, idname, **kwargs):
        self.log.append(("menu", idname))

    def prop(self, data, name, **kwargs):
        if name.startswith('["'):  # a custom property (the groom's ctl_ controls)
            if name[2:-2] not in data.keys():
                raise AttributeError("%s has no custom property %s" % (data, name))
            self.log.append(("prop", name))
            return
        bu.FakeLayout.prop(self, data, name, **kwargs)


def helper_graph(scalp):
    return process.call("get_graph", session=groom.runtime(scalp).session)["graph"]


def node_of(tree, name):
    return next((n for n in tree.nodes if gt.ours(n) and n.gl_name == name), None)


def settle(scalp):
    """What Blender's event loop does after an edit: the tree rebuilt, the groom evaluated."""
    gt.flush()
    groom.flush()


class GraphEditorTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        for o in list(bpy.data.objects):
            bpy.data.objects.remove(o)
        cls.head = bu.head_object()
        graph.presets()
        assert bpy.ops.groomlab.add_groom("EXEC_DEFAULT", preset="hair_basics", guides=30) == {"FINISHED"}

    def tree(self):
        return gt.tree_of(self.head)

    def param(self, node, name):
        return process.call("get_param", session=groom.runtime(self.head).session, node=node, param=name)["value"]

    def assert_tree_is_graph(self, positions=True):
        data = helper_graph(self.head)
        tree = self.tree()
        nodes = {n.gl_name: n for n in tree.nodes if gt.ours(n)}
        self.assertEqual(len(nodes), len(tree.nodes))
        self.assertEqual(set(nodes), {n["name"] for n in data["nodes"]})
        for gnode in data["nodes"]:
            node = nodes[gnode["name"]]
            self.assertEqual(node.name, gnode["name"])
            self.assertEqual(node.gl_type, gnode["type"])
            self.assertEqual(node.bl_idname, gt.NODE_PREFIX + gnode["type"])
            self.assertEqual(node.gl_is_output, data.get("output") == gnode["name"])
            self.assertEqual(bool(node.mute), bool(gnode.get("bypass")))
            if positions:
                self.assertAlmostEqual(node.location.x, gnode["ui"]["x"], 3)
                self.assertAlmostEqual(node.location.y, -gnode["ui"]["y"], 3)
        links = {(l.from_node.name, l.to_node.name, l.to_socket.identifier) for l in tree.links}
        self.assertEqual(links, {(c["from"], c["to"], c["input"]) for c in data["connections"]})
        return data

    # ---- In order: each builds on the groom the one before left -------------------------------

    def test_1_tree_from_preset(self):
        tree = self.tree()
        self.assertIsNotNone(tree)
        self.assertEqual(tree.bl_idname, "GroomLabGraphTree")
        self.assertEqual(tree.gl_scalp, self.head)
        self.assertTrue(tree.use_fake_user)
        data = self.assert_tree_is_graph()
        self.assertEqual(len(data["nodes"]), len(self.head.groomlab.nodes))  # the 3D view's list, the same nodes
        # Ports typed by port type, in Maya's wire colors.
        scalp_node, interp = node_of(tree, "scalp"), node_of(tree, "interpolate")
        self.assertEqual(scalp_node.outputs[0].bl_idname, "GroomLabSocketMesh")
        self.assertEqual(interp.inputs["guides"].bl_idname, "GroomLabSocketGuides")
        self.assertEqual(interp.inputs["strands"].bl_idname, "GroomLabSocketStrands")
        color = type(interp.inputs["strands"]).draw_color_simple()
        self.assertEqual([round(c * 255) for c in color[:3]], [232, 168, 92])
        # The output node; nodes tinted by category; the type's params as properties with their ranges.
        self.assertTrue(node_of(tree, data["output"]).gl_is_output)
        self.assertTrue(interp.use_custom_color)
        clump = node_of(tree, "clump")
        rna = clump.bl_rna.properties
        self.assertEqual(rna["p_strength"].soft_min, 0.0)  # repelling is the Repel node's
        self.assertEqual(rna["p_strength"].soft_max, 1.0)
        # A fraction as a percentage, as Maya and the app show it: 0.25 stored reads 25 %.
        self.assertEqual(rna["p_strengthRandom"].subtype, "PERCENTAGE")
        self.assertEqual(rna["p_strengthRandom"].soft_max, 100.0)
        self.assertAlmostEqual(clump.p_strengthRandom, 100.0 * self.param("clump", "strengthRandom"), 4)
        self.assertAlmostEqual(gt.property_value(clump, next(s for s in gt._specs()["Clump"]["params"]
                                                            if s["name"] == "strengthRandom"), bpy.context.scene),
                               self.param("clump", "strengthRandom"), 6)
        self.assertIn("clump center", rna["p_strength"].description)
        self.assertAlmostEqual(clump.p_strength, self.param("clump", "strength"), 6)
        self.assertEqual(node_of(tree, "scatter").bl_rna.properties["p_length"].unit, "LENGTH")
        # The Add menu's categories: Maya's, with the helper's types (Compound and Input left out).
        cats = dict(gt.categories())
        self.assertIn("Clump", cats["Look"])
        self.assertIn("Scatter", cats["Grow"])
        offered = [item.label for c in ge._add_categories() for item in c.items(None)]
        self.assertIn("Clump", offered)
        self.assertNotIn("Compound", offered)
        self.assertIn("Soft Frizz", offered)  # the node library's compound nodes (Compound Nodes)
        self.assertIn("Wave", offered)  # and its script nodes (Script Nodes)
        self.assertNotIn("Script", offered)
        # The categories, labels and keys are the core's (node_catalog.h, shortcuts.h), not the add-on's.
        specs = graph.operator_specs()
        titles = [t for _, t in sorted({(s["categoryOrder"], s["categoryTitle"]) for s in specs.values()})]
        self.assertEqual([t for t in gt.CATEGORY_TITLES if t in titles], titles)
        self.assertIn("Linked Groom", offered)  # the Reference node's label
        self.assertIn("Gravity", cats["Deform"])
        tool_ops = importlib.import_module(bu.MODULE + ".tool_ops")
        self.assertTrue(process.running())
        self.assertEqual(tool_ops.shortcuts(), list(tool_ops.SHORTCUTS))  # the fallback matches the helper's
        self.assertGreater(groom.runtime(self.head).last["strandCount"], 100)

    def test_1b_modifier_stack(self):
        before = {n.name for n in self.head.groomlab.nodes}
        graph.edit_stack(self.head, "add", "", "Curl")
        made, = {n.name for n in self.head.groomlab.nodes} - before
        self.assertEqual(self.head.groomlab.params_node, made)
        graph.edit_stack(self.head, "toggle", made, "")
        rows = graph.modifier_stack(self.head)["rows"]
        self.assertTrue(next(row for row in rows if row["name"] == made)["bypass"])
        for index in (-1, 0):
            graph.edit_stack(self.head, "move", made, "", target=rows[index]["name"])
            rows = graph.modifier_stack(self.head)["rows"]
            self.assertEqual(rows[index]["name"], made)
            self.assertTrue(rows[index]["bypass"])
            self.assertEqual(self.head.groomlab.params_node, made)
        graph.edit_stack(self.head, "remove", made, "")
        self.assertEqual({n.name for n in self.head.groomlab.nodes}, before)

    def test_2_edits_in_the_tree(self):
        head, tree = self.head, self.tree()
        rt = groom.runtime(head)
        serial = rt.last["serial"]
        noise, color = node_of(tree, "noise"), node_of(tree, "color")
        # A Gravity node added (the Add menu), then wired between noise and color.
        gravity = tree.nodes.new(gt.NODE_PREFIX + "Gravity")
        gravity.location = (noise.location.x + 120, noise.location.y - 200)
        name = gravity.gl_name
        self.assertTrue(name)
        self.assertEqual(gravity.name, name)
        self.assertIn(name, [n["name"] for n in helper_graph(head)["nodes"]])
        settle(head)  # the tree made again from the graph: the node stays where it was dropped
        gravity = node_of(tree, name)
        self.assertAlmostEqual(gravity.location.x, noise.location.x + 120, 3)
        ui = next(n for n in helper_graph(head)["nodes"] if n["name"] == name)["ui"]
        self.assertAlmostEqual(ui["x"], noise.location.x + 120, 3)  # in the graph, Maya's y down
        self.assertAlmostEqual(ui["y"], -(noise.location.y - 200), 3)
        noise, color = node_of(tree, "noise"), node_of(tree, "color")
        link = next(l for l in tree.links if l.from_node == noise and l.to_node == color)
        tree.links.remove(link)
        tree.links.new(noise.outputs[0], gravity.inputs["strands"])
        tree.links.new(gravity.outputs[0], color.inputs["strands"])
        settle(head)
        conns = {(c["from"], c["to"], c["input"]) for c in helper_graph(head)["connections"]}
        self.assertIn(("noise", name, "strands"), conns)
        self.assertIn((name, "color", "strands"), conns)
        self.assertNotIn(("noise", "color", "strands"), conns)
        self.assertEqual(rt.errors, [])
        self.assertNotEqual(rt.last["serial"], serial)  # the hair changed
        self.assertIn(name, [n.name for n in head.groomlab.nodes])  # the 3D view's list follows
        self.assert_tree_is_graph()

        # A link the graph refuses (a mesh into strands): it goes away, the graph keeps its own.
        tree.links.new(node_of(tree, "scalp").outputs[0], node_of(tree, "color").inputs["strands"])
        self.assertTrue(gt.message(head))
        settle(head)
        self.assertIn((name, "color", "strands"), {(c["from"], c["to"], c["input"]) for c in helper_graph(head)["connections"]})
        self.assert_tree_is_graph()

        # Renamed (F2), muted (Bypass), deleted (X): the helper's graph follows.
        node_of(tree, name).name = "falling"
        settle(head)
        self.assertIn("falling", [n["name"] for n in helper_graph(head)["nodes"]])
        self.assertIn(("falling", "color", "strands"), {(c["from"], c["to"], c["input"]) for c in helper_graph(head)["connections"]})
        node_of(tree, "falling").mute = True
        settle(head)
        self.assertTrue(next(n for n in helper_graph(head)["nodes"] if n["name"] == "falling").get("bypass"))
        self.assertEqual(rt.errors, [])
        tree.nodes.remove(node_of(tree, "falling"))
        settle(head)
        self.assertNotIn("falling", [n["name"] for n in helper_graph(head)["nodes"]])
        tree.links.new(node_of(tree, "noise").outputs[0], node_of(tree, "color").inputs["strands"])  # closed again
        settle(head)
        self.assertEqual(rt.errors, [])
        self.assert_tree_is_graph()

        # A compound node from the library (the Add menu's Compound Nodes): a Compound holding its
        # copy, evaluated by the core.
        with gt.building():
            frizz = tree.nodes.new(gt.NODE_PREFIX + "Compound")
            frizz.gl_library = "node:groomlab.soft_frizz"
            frizz.location = (noise.location.x, noise.location.y - 400)
        gt.sync_from_tree(tree)
        settle(head)
        added = next(n for n in helper_graph(head)["nodes"] if n["name"] == "softFrizz")
        self.assertEqual(added["params"]["definition"]["id"], "groomlab.soft_frizz")
        self.assertEqual(rt.errors, [])
        tree.nodes.remove(node_of(tree, "softFrizz"))
        settle(head)
        self.assert_tree_is_graph()
        # A script node from the library (the Add menu's Script Nodes): a Script node holding its
        # file, its params the header's, evaluated by the core.
        with gt.building():
            wave = tree.nodes.new(gt.NODE_PREFIX + "Script")
            wave.gl_library = "node:groomlab.wave"
            wave.location = (noise.location.x, noise.location.y - 400)
        gt.sync_from_tree(tree)
        settle(head)
        added = next(n for n in helper_graph(head)["nodes"] if n["name"] == "wave")
        self.assertEqual((added["type"], added["params"]["definition"]["id"]), ("Script", "groomlab.wave"))
        self.assertIn("amplitude", [p["name"] for p in gt.node_param_specs(node_of(tree, "wave"))])
        self.assertEqual(rt.errors, [])
        tree.nodes.remove(node_of(tree, "wave"))
        settle(head)
        self.assert_tree_is_graph()

        # A duplicate (Shift+D): a node of its own with the copied node's params.
        clump = node_of(tree, "clump")
        clump.p_strength = 0.25
        with gt.building():
            copy = tree.nodes.new(gt.NODE_PREFIX + "Clump")
            copy.gl_copy_of = "clump"  # what Node.copy() leaves on a duplicate
            copy.location = (clump.location.x, clump.location.y - 300)
        gt.sync_from_tree(tree)
        settle(head)
        self.assertTrue(copy.gl_name and copy.gl_name != "clump")
        self.assertAlmostEqual(self.param(copy.gl_name, "strength"), 0.25, 6)
        tree.nodes.remove(node_of(tree, copy.gl_name))
        settle(head)
        self.assert_tree_is_graph()

    def test_3_params(self):
        head, tree = self.head, self.tree()
        scene = bpy.context.scene
        noise = node_of(tree, "noise")
        # A length in scene units (meters), centimeters in the helper; then a centimeter scene.
        noise.p_amplitude = 0.004
        self.assertAlmostEqual(self.param("noise", "amplitude"), 0.4, 5)
        scene.unit_settings.scale_length = 0.01
        noise.p_amplitude = 0.5
        self.assertAlmostEqual(self.param("noise", "amplitude"), 0.5, 5)
        scene.unit_settings.scale_length = 1.0
        gt.values_changed(head, "noise")
        self.assertAlmostEqual(noise.p_amplitude, 0.005, 6)
        # A choice, an int, a bool, a color.
        noise.p_coherence = "world"
        self.assertEqual(self.param("noise", "coherence"), "world")
        noise.p_octaves = 3
        self.assertEqual(self.param("noise", "octaves"), 3)
        # Numbers with a soft range draw as fill sliders (the name inside); a seed (no range) as a field.
        specs = noise.gl_param_specs
        for name, slider in (("amplitude", True), ("frequency", True), ("octaves", True), ("seed", False)):
            self.assertEqual(ge.fill_slider(noise, gt.prop_name(name), specs[name]), slider, name)
        clump = node_of(tree, "clump")
        clump.p_respectParts = False
        self.assertIs(self.param("clump", "respectParts"), False)
        color = node_of(tree, "color")
        color.p_dye = (1.0, 0.5, 0.25)
        self.assertEqual(self.param("color", "dye"), [1.0, 0.5, 0.25])
        self.assertIn("octaves", noise.gl_summary + json.dumps(gt.values(noise)))
        # From the 3D view's panel: the node shows it.
        g = head.groomlab
        g.node_index = [n.name for n in g.nodes].index("noise")
        frequency = {p.name: p for p in g.params}["frequency"]
        setattr(frequency, "value_" + frequency.widget, 7.0)
        spec = node_of(tree, "noise").gl_param_specs["frequency"]
        self.assertAlmostEqual(node_of(tree, "noise").p_frequency,
                               units.to_ui(spec.get("unit", ""), self.param("noise", "frequency"), scene), 5)
        self.assertAlmostEqual(node_of(tree, "noise").p_frequency, 7.0, 5)
        # A ramp through its curve widget (a Float Curve node): the helper's param follows.
        curve = gt.ramp_node(noise, "profile")
        self.assertIsNotNone(curve)
        points = curve.mapping.curves[0].points
        points.new(0.5, 0.2)
        curve.mapping.update()
        self.assertTrue(gt.ramp_changed(curve))
        self.assertTrue(gt.sync_ramps(tree))
        self.assertEqual(self.param("noise", "profile"), [[0.0, 0.0], [0.5, 0.2], [1.0, 1.0]])
        self.assertFalse(gt.ramp_changed(curve))
        # The param menu's Curve Presets (choices.json's rampPresets, as Maya and the app offer them)
        # and Flip Curve: the param and the widget both.
        self.assertIn("param.ramp", ge.param_state(noise, noise.gl_param_specs["profile"], head)[0])
        self.assertEqual(bpy.ops.groomlab.graph_ramp_preset(node="noise", param="profile", preset="tipOnly"), {"FINISHED"})
        self.assertEqual(self.param("noise", "profile"), [[0, 0], [0.6, 0], [1, 1]])
        self.assertEqual(gt.ramp_value(gt.ramp_node(noise, "profile")), [[0.0, 0.0], [0.6, 0.0], [1.0, 1.0]])
        self.assertFalse(gt.ramp_changed(gt.ramp_node(noise, "profile")))
        self.assertEqual(bpy.ops.groomlab.graph_ramp_preset(node="noise", param="profile", preset="flip"), {"FINISHED"})
        self.assertEqual(self.param("noise", "profile"), [[0.0, 1], [0.4, 0], [1.0, 0]])
        # Handles (issue #102): a corner key is a Vector point in Blender's curve; while the curve is
        # not edited there the value keeps its handles; edited, a Vector point reads as a corner
        # (straight toward each neighbor). Flip mirrors them.
        ga = importlib.import_module(bu.MODULE + ".graph_authoring")
        handled = [[0.0, 0.0], [0.5, 1.0, 2.0, 0.0], [1.0, 1.0, 0.5]]
        gt.write_ramp(noise, "profile", handled)
        curve = gt.ramp_node(noise, "profile")
        self.assertEqual([p.handle_type for p in curve.mapping.curves[0].points], ["AUTO_CLAMPED", "VECTOR", "AUTO_CLAMPED"])
        self.assertEqual(gt.ramp_value(curve), handled)
        self.assertEqual(ga.flipped_ramp(handled), [[0.0, 1.0, -0.5], [0.5, 1.0, 0.0, -2.0], [1.0, 0.0]])
        self.assertEqual(ga.flipped_ramp([[0.0, 0.0], [0.5, 1.0, 2.0, 0.0, 0.25, 0.75]])[0], [0.5, 1.0, -0.0, -2.0, 0.75, 0.25])
        curve.mapping.curves[0].points[2].location = (1.0, 0.8)
        curve.mapping.update()
        self.assertTrue(gt.ramp_changed(curve))
        read = gt.ramp_value(curve)
        self.assertEqual([len(k) for k in read], [2, 4, 2])
        self.assertAlmostEqual(read[1][2], 2.0, 4)
        self.assertAlmostEqual(read[1][3], -0.4, 4)
        # The curve's ends (the core's Ramp::withEnds, as Maya and the app): a point at 0 and at 1,
        # added where the value has none (the value as it came until edited), an end dragged
        # sideways goes back (its height kept), a removed end comes back; one key: two ends, saved
        # as two once edited.
        gt.write_ramp(noise, "profile", [[0.0, 1.0], [0.2, 0.0]])
        curve = gt.ramp_node(noise, "profile")
        points = curve.mapping.curves[0].points
        self.assertEqual([tuple(round(c, 4) for c in p.location) for p in points], [(0.0, 1.0), (0.2, 0.0), (1.0, 0.0)])
        self.assertEqual(gt.ramp_value(curve), [[0.0, 1.0], [0.2, 0.0]])
        points[0].location = (0.1, 0.7)
        curve.mapping.update()
        read = gt.ramp_value(curve)
        self.assertEqual((read[0][0], round(read[0][1], 4), read[-1][0]), (0.0, 0.7, 1.0))
        curve["gl_written"] = json.dumps(gt._curve_points(curve))
        points.remove(points[2])
        curve.mapping.update()
        read = gt.ramp_value(curve)
        self.assertEqual(len(read), 3)
        self.assertEqual((read[-1][0], read[-1][1]), (1.0, 0.0))
        gt.write_ramp(noise, "profile", [[0.0, 0.5]])
        curve = gt.ramp_node(noise, "profile")
        self.assertEqual(len(curve.mapping.curves[0].points), 2)
        self.assertEqual(gt.ramp_value(curve), [[0.0, 0.5]])
        curve.mapping.curves[0].points[1].location = (1.0, 0.25)
        curve.mapping.update()
        self.assertEqual([[k[0], round(k[1], 4)] for k in gt.ramp_value(curve)], [[0.0, 0.5], [1.0, 0.25]])
        groom.flush()
        self.assertEqual(groom.runtime(head).errors, [])

        # The sidebar panel: header, sections (Advanced folded), the curve widget, showWhen.
        def drawn(node):
            log = []
            ge.draw_node_panel(PanelLayout(log), bpy.context, node)
            return log, {entry[1] for entry in log if entry[0] == "prop"}

        clump = node_of(tree, "clump")
        tree.nodes.active = clump
        log, props = drawn(clump)
        self.assertIn("name", props)
        self.assertIn(gt.ADVANCED, [s for s, _ in gt.param_sections(gt.node_param_specs(clump))])
        self.assertTrue(ge.is_folded("Clump", gt.ADVANCED))
        # (Those shown at the node's values: flatDirection, say, only with flatness.)
        specs = {s["name"]: s for s in gt.node_param_specs(clump)}
        value_of = lambda name: getattr(clump, gt.prop_name(name), None)  # noqa: E731
        # (Not the retired ones, repelRadius and hairWidth: no panel shows them on a new Clump.)
        advanced = {gt.prop_name(n) for n, s in specs.items()
                    if s.get("advanced") and not s.get("retiredIn") and gt.shown_when(s, value_of, specs.get)} & \
            set(clump.bl_rna.properties.keys())
        self.assertTrue(advanced)
        self.assertFalse(advanced & props)  # folded
        self.assertIn("p_strength", props)
        self.assertEqual(bpy.ops.groomlab.graph_fold(op_type="Clump", section=gt.ADVANCED), {"FINISHED"})
        self.assertTrue(advanced <= drawn(clump)[1])  # open, for every Clump this session
        bpy.ops.groomlab.graph_fold(op_type="Clump", section=gt.ADVANCED)
        log, _ = drawn(node_of(tree, "noise"))
        self.assertIn(("curve", gt.ramp_node(node_of(tree, "noise"), "profile").name), log)
        # showWhen: a param with a condition shows exactly when its condition holds (and the param
        # it names shows: Clump's count hides with clumpBy).
        checked = 0
        for node in [n for n in tree.nodes if gt.ours(n) and not n.gl_spec_json]:
            specs = {s["name"]: s for s in gt.node_param_specs(node)}
            for spec in specs.values():
                prop = gt.prop_name(spec["name"])
                if not spec.get("showWhen") or spec.get("advanced") or spec.get("group") or prop not in node.bl_rna.properties:
                    continue
                params = gt.values(node)
                holds = gt.shown_when(spec, lambda q: params.get(q, specs.get(q, {}).get("default")), specs.get)
                self.assertEqual(prop in drawn(node)[1], holds, (node.name, spec["name"]))
                checked += 1
        self.assertGreater(checked, 0)

        # Attribute params: Clump's clumpChannel writes, its within reads (a menu of the attributes
        # reaching the node; none by default: no node note).
        def channels():
            ge.node_channels(head)
            ge._run_deferred()  # the helper's graph_channels, fetched outside drawing
            return ge.node_channels(head)

        info = channels()["clump"]
        self.assertTrue(any(w["param"] == "clumpChannel" for w in info["writes"]), info)
        bpy.ops.groomlab.graph_fold(op_type="Clump", section=gt.ADVANCED)
        log, _ = drawn(node_of(tree, "clump"))
        bpy.ops.groomlab.graph_fold(op_type="Clump", section=gt.ADVANCED)
        self.assertIn(("label", "Writes"), log)
        self.assertIn(("label", "Reads"), log)
        self.assertIn(("operator", "groomlab.graph_pick_attribute"), log)
        self.assertIn(("prop", "p_within"), log)
        self.assertNotIn("clump", ge.attribute_notes(head))
        # HairColor reading a name nothing writes: a note on the node; back to clumpId, none.
        color = node_of(tree, "color")
        color.p_clumpChannel = "nothing"
        settle(head)
        channels()
        self.assertIn("reads the attribute nothing", ge.node_notes(head).get("color", ""))
        color.p_clumpChannel = "clumpId"
        settle(head)
        channels()
        self.assertNotIn("color", ge.attribute_notes(head))

    def test_3b_layer_panel(self):
        """Layers and ColorLayers as a paint program's layer panel: the selected layer's Mode and
        Opacity on top, the layers top first; a layer added above the selected one, moved, removed."""
        head = self.head
        made, error = graph.add_node(head, "Layers")
        self.assertFalse(error)
        graph.set_param(head, made, "layer1", 0.25)
        graph.set_param(head, made, "layer2", 0.75)
        settle(head)

        def drawn():
            log = []
            ge.draw_node_panel(PanelLayout(log), bpy.context, node_of(self.tree(), made))
            props = [e[1] for e in log if e[0] == "prop"]
            rows = [(e[2], e[3]) for e in log if e[0] == "button" and e[1] == "groomlab.graph_layer_select"]
            return log, props, rows

        # Top first, the top one selected; its Mode and Opacity above the list; no Layer sections, no count.
        log, props, rows = drawn()
        self.assertEqual(rows, [("Layer 2", True), ("Layer 1", False)])
        self.assertLess(props.index("p_layer2Mode"), props.index("p_layer2"))
        self.assertLess(props.index("p_layer2Opacity"), props.index("p_layer2"))
        self.assertNotIn("p_layer1Mode", props)
        self.assertNotIn("p_layer1Opacity", props)
        self.assertLess(props.index("p_layer2On"), props.index("p_layer1On"))
        self.assertLess(props.index("p_layer2"), props.index("p_layer1"))
        self.assertNotIn("p_layers", props)
        self.assertNotIn(("operator", "groomlab.graph_fold"), log)
        for op in ("groomlab.graph_layer_add", "groomlab.graph_layer_remove", "groomlab.graph_layer_move"):
            self.assertIn(("operator", op), log)
        # Selected: layer 1, its Mode and Opacity on top.
        self.assertEqual(bpy.ops.groomlab.graph_layer_select(node=made, layer=1), {"FINISHED"})
        log, props, rows = drawn()
        self.assertEqual(rows, [("Layer 2", False), ("Layer 1", True)])
        self.assertIn("p_layer1Mode", props)
        self.assertNotIn("p_layer2Mode", props)
        # Add: a clear layer above the selected one, selected; the one above it moves up.
        self.assertEqual(bpy.ops.groomlab.graph_layer_add(node=made), {"FINISHED"})
        settle(head)
        self.assertEqual(self.param(made, "layers"), 3)
        self.assertEqual([self.param(made, "layer%d" % k) for k in (1, 3)], [0.25, 0.75])
        self.assertEqual(self.param(made, "layer2Opacity"), 0.0)
        self.assertEqual(ge.selected_layer(node_of(self.tree(), made)), 2)
        self.assertEqual(drawn()[2], [("Layer 3", False), ("Layer 2", True), ("Layer 1", False)])
        # Move: down, the values with it; the selection follows.
        self.assertEqual(bpy.ops.groomlab.graph_layer_move(node=made, direction="DOWN"), {"FINISHED"})
        settle(head)
        self.assertEqual([self.param(made, "layer%d" % k) for k in (2, 3)], [0.25, 0.75])
        self.assertEqual(self.param(made, "layer1Opacity"), 0.0)
        self.assertEqual(ge.selected_layer(node_of(self.tree(), made)), 1)
        self.assertEqual(bpy.ops.groomlab.graph_layer_move(node=made, direction="DOWN"), {"CANCELLED"})  # the bottom
        # Remove: the clear one; the layers above move down.
        self.assertEqual(bpy.ops.groomlab.graph_layer_remove(node=made), {"FINISHED"})
        settle(head)
        self.assertEqual(self.param(made, "layers"), 2)
        self.assertEqual([self.param(made, "layer%d" % k) for k in (1, 2)], [0.25, 0.75])
        self.assertEqual(bpy.ops.groomlab.graph_layer_remove(node=made), {"FINISHED"})
        settle(head)
        self.assertEqual(self.param(made, "layers"), 1)
        self.assertEqual(bpy.ops.groomlab.graph_layer_remove(node=made), {"CANCELLED"})  # one layer left
        self.assertEqual(drawn()[2], [("Layer 1", True)])
        graph.remove_node(head, made)
        # ColorLayers: the same panel, a color per layer.
        made, error = graph.add_node(head, "ColorLayers")
        self.assertFalse(error)
        settle(head)
        log, props, rows = drawn()
        self.assertEqual(rows, [("Layer 2", True), ("Layer 1", False)])
        self.assertIn("p_layer2Opacity", props)
        self.assertLess(props.index("p_layer2"), props.index("p_layer1"))
        graph.remove_node(head, made)
        settle(head)
        self.assertEqual(groom.runtime(head).errors, [])

    def test_4_presets(self):
        head, tree = self.head, self.tree()
        self.assertEqual(bpy.ops.groomlab.graph_presets_refresh(), {"FINISHED"})
        self.assertIn("Hair", ge.preset_categories())
        log = []
        ge.GROOMLAB_MT_graph_presets.draw(type("M", (), {"layout": PanelLayout(log)}), bpy.context)
        self.assertIn(("menu", "GROOMLAB_MT_graph_submenu"), log)  # a submenu per category (graph_ui.json's presetMenu)
        self.assertIn(("operator", "groomlab.graph_save_preset"), log)
        hair = next(k for k, (label, _) in gu._submenus.items() if label == "Hair")
        first = gu._submenus[hair][1][0]  # a preset: Apply, Insert After Selected Node
        self.assertEqual(first[0], "menu")
        self.assertEqual([(e[1], e[2], e[3].get("mode")) for e in gu._submenus[first[2]][1]],
                         [("Preview on Sample Hair...", "groomlab.graph_preview_preset", None),
                          ("Replace Graph", "groomlab.graph_preset", "APPLY"),
                          ("Add to Current Graph", "groomlab.graph_preset", "INSERT")])
        tip = ge.GROOMLAB_OT_graph_preset.description(bpy.context, type("P", (), {"name": "frizz", "mode": "INSERT"}))
        self.assertIn("Compound", tip)
        self.assertTrue(tip.startswith((ge.preset_info("frizz").get("description") or "frizz").rstrip(".")))
        # Apply: the tree is the preset's graph, laid out as the preset is.
        self.assertEqual(bpy.ops.groomlab.graph_preset(name="curly", mode="APPLY"), {"FINISHED"})
        data = self.assert_tree_is_graph()
        self.assertIn("Curl", {n["type"] for n in data["nodes"]})
        # Insert after the selected node: a Compound with the look's exposed params.
        tree = self.tree()
        after = next(n["name"] for n in data["nodes"] if n["type"] == "Curl")
        for n in tree.nodes:
            n.select = n.name == after
        tree.nodes.active = node_of(tree, after)
        x_after = node_of(tree, after).location.x
        self.assertEqual(bpy.ops.groomlab.graph_preset(name="frizz", mode="INSERT"), {"FINISHED"})
        data = self.assert_tree_is_graph()
        look = next(n for n in tree.nodes if gt.ours(n) and n.gl_type == "Compound")
        self.assertEqual(tree.nodes.active, look)
        self.assertIn((after, look.gl_name, "strands"), {(c["from"], c["to"], c["input"]) for c in data["connections"]})
        self.assertAlmostEqual(look.location.x, x_after + gt.LAYOUT_DX, 3)
        exposed = {p.name: p for p in look.gl_params}
        self.assertIn("amount", exposed)
        self.assertEqual(exposed["amount"].widget, "length")
        exposed["amount"].value_length = 0.003  # meters
        self.assertAlmostEqual(self.param(look.gl_name, "amount"), 0.3, 5)
        log = []
        ge.draw_node_panel(PanelLayout(log), bpy.context, look)
        self.assertIn(("prop", "value_length"), log)
        # Its actions (graph_ui.json's nodeActions for a Compound) at the top, before any param.
        self.assertEqual(ge.draw_pinned_actions(PanelLayout([]), bpy.context, look)[:2],
                         ["compound.ungroup", "compound.saveAsNode"])
        ungroup = log.index(("operator", "groomlab.graph_ungroup"))
        self.assertLess(ungroup, log.index(("prop", "value_length")))
        self.assertEqual(ge.draw_pinned_actions(PanelLayout([]), bpy.context, node_of(tree, after)), [])  # a Curl: none
        settle(head)
        self.assertEqual(groom.runtime(head).errors, [])

    def test_5_positions(self):
        head, tree = self.head, self.tree()
        rt = groom.runtime(head)
        node = next(n for n in tree.nodes if gt.ours(n) and n.gl_type == "Curl")
        name = node.gl_name
        node.location = (node.location.x + 100.5, node.location.y - 50.25)
        moved = (node.location.x, node.location.y)
        self.assertFalse(gt.sync_from_tree(tree))  # a move is no edit
        # An edit from elsewhere (the 3D view's panel): the tree rebuilt, the move kept.
        made, error = graph.add_node(head, "Gravity", after=name)
        settle(head)
        node = node_of(tree, name)
        self.assertAlmostEqual(node.location.x, moved[0], 3)
        self.assertAlmostEqual(node.location.y, moved[1], 3)
        self.assert_tree_is_graph()
        # Undo (Blender restores the tree and the groom's graph text; the helper takes it back).
        before = head.groomlab.graph_json
        node_of(tree, made).location = (0.0, 400.0)
        tree.nodes.remove(node_of(tree, made))
        settle(head)
        self.assertNotIn(made, [n["name"] for n in helper_graph(head)["nodes"]])
        head.groomlab.graph_json = before  # what undo gives back
        with gt.building():
            again = tree.nodes.new(gt.NODE_PREFIX + "Gravity")
            again.name = again.gl_name = made
            again.location = (12.0, -34.0)  # the tree as undone (its own positions)
        gt.after_undo()
        settle(head)
        self.assertIn(made, [n["name"] for n in helper_graph(head)["nodes"]])
        self.assertAlmostEqual(node_of(tree, made).location.x, 12.0, 3)
        self.assertAlmostEqual(node_of(tree, made).location.y, -34.0, 3)
        self.assertAlmostEqual(node_of(tree, name).location.x, moved[0], 3)
        data = self.assert_tree_is_graph()
        self.assertEqual(rt.errors, [])
        # Tidy Layout: Maya's columns.
        self.assertEqual(bpy.ops.groomlab.graph_tidy(), {"FINISHED"})
        data = self.assert_tree_is_graph()
        self.assertEqual(next(n for n in data["nodes"] if n["name"] == "scalp")["ui"], {"x": 0.0, "y": 0.0})
        # Moved, then saved: the .groom holds the positions where Maya's editor reads them.
        node = node_of(tree, name)
        node.location = (777.0, -333.0)
        path = os.path.join(bu.TMP, "graph_positions.groom")
        groom.save_groom(head, path)
        with open(path, encoding="utf-8") as f:
            saved = json.load(f)
        ui = next(n for n in saved["graph"]["nodes"] if n["name"] == name)["ui"]
        self.assertEqual((ui["x"], ui["y"]), (777.0, 333.0))
        self.assertTrue(all(isinstance(n.get("ui"), dict) for n in saved["graph"]["nodes"]))
        # Opened again (as from Maya): the file's layout.
        node.location = (0.0, 0.0)
        self.assertEqual(bpy.ops.groomlab.load_groom(filepath=path), {"FINISHED"})
        self.assertAlmostEqual(node_of(self.tree(), name).location.x, 777.0, 3)
        self.assertAlmostEqual(node_of(self.tree(), name).location.y, -333.0, 3)

    def test_5b_pins_as_reroutes(self):
        head = self.head
        rt = groom.runtime(head)
        session = rt.session

        def call(cmd, **args):
            return process.call(cmd, session=session, **args)

        def pin_node(pin):
            return next((r for r in gt.reroutes(self.tree()) if gt.pin_of(r) == pin), None)

        def tree_links():
            return {(l.from_node.name, l.to_node.name, l.to_socket.identifier) for l in self.tree().links}

        def pins():
            return helper_graph(head).get("pins") or {"points": [], "routes": []}

        # Two Gravity nodes off interpolate (a branch nothing reads): one output into two inputs.
        src = "interpolate"
        other = next(to for (to, inp), (frm, _) in gt.connections_of(helper_graph(head)).items() if frm == src and inp == "strands")
        g1, g2 = (call("edit_graph", op="add_node", type="Gravity", x=600.0 + 200.0 * i, y=900.0)["name"] for i in range(2))
        # Off to the side and unfed: the core's warnings (GraphEdit::problems, Maya's unused_problems),
        # nothing that stops the groom.
        answer = gt.graph_problems(head)
        self.assertEqual(answer["problems"], [])
        self.assertEqual(answer["unused"], ["%s.strands is not connected" % g for g in (g1, g2)])
        self.assertNotIn(g1, answer["feeding"])
        self.assertIn(src, answer["feeding"])
        for g in (g1, g2):
            call("edit_graph", op="connect", **{"from": src, "to": g, "input": "strands"})
        self.assertEqual(gt.graph_problems(head)["unused"], [])
        # The graph's pins (Maya's) as reroutes: the link into g1 through pin1 and pin2, into g2
        # through pin1 (a bundle: one reroute, two links out); a route whose link is not there is
        # left out, and the pin only it passes.
        gt.set_positions(head, {}, pins={
            "points": [{"id": "pin1", "x": 400.0, "y": 850.0}, {"id": "pin2", "x": 500.0, "y": 880.0},
                       {"id": "pin7", "x": 0.0, "y": 0.0}],
            "routes": [{"from": src, "to": g1, "input": "strands", "via": ["pin1", "pin2"]},
                       {"from": src, "to": g2, "input": "strands", "via": ["pin1"]},
                       {"from": "scalp", "to": other, "input": "strands", "via": ["pin7"]}]})
        # Kept by the core's rules (graph_pins.h), every host's: pruned and in order as stored, the
        # routes following a rename; as a reroute (one input) draws them, a route reaching a pin
        # from elsewhere than the one before is left out.
        self.assertEqual([p["id"] for p in pins()["points"]], ["pin1", "pin2"])
        self.assertEqual([(r["to"], r["via"]) for r in pins()["routes"]], sorted([(g1, ["pin1", "pin2"]), (g2, ["pin1"])]))
        call("edit_graph", op="rename_node", name=g2, newName="renamedGravity")
        self.assertIn({"from": src, "to": "renamedGravity", "input": "strands", "via": ["pin1"]}, pins()["routes"])
        call("edit_graph", op="rename_node", name="renamedGravity", newName=g2)
        crossed = dict(pins(), routes=[dict(r, via=["pin2"]) if r["to"] == g2 else r for r in pins()["routes"]])
        points, routes = gt.prune_pins(crossed, gt.connections_of(helper_graph(head)))
        self.assertEqual((sorted(points), sorted(routes)), (["pin1", "pin2"], [(g1, "strands")]))
        gt.rebuild(head)
        settle(head)
        tree = self.tree()
        self.assertEqual(sorted(gt.pin_of(r) for r in gt.reroutes(tree)), ["pin1", "pin2"])
        r1, r2 = pin_node("pin1"), pin_node("pin2")
        pin_in = r1.inputs[0].identifier
        self.assertEqual(gt.get_location(r1), (400.0, -850.0))
        links = tree_links()
        self.assertTrue({(src, r1.name, pin_in), (r1.name, r2.name, pin_in), (r2.name, g1, "strands"),
                         (r1.name, g2, "strands")} <= links)
        self.assertFalse({(src, g1, "strands"), (src, g2, "strands")} & links)
        self.assertEqual(len([l for l in tree.links if l.from_node == r1]), 2)
        self.assertFalse(gt.sync_from_tree(tree))  # the tree is the graph
        self.assertEqual(rt.errors, [])
        serial, depth = rt.last["serial"], call("undo_state")["undoDepth"]

        # A reroute moved: layout, as a node's move (with the next edit, a save, a preset).
        gt.set_location(r2, (520.0, -900.0))
        self.assertFalse(gt.sync_from_tree(tree))
        gt.push_positions(head)
        self.assertEqual(pins()["points"], [{"id": "pin1", "x": 400.0, "y": 850.0}, {"id": "pin2", "x": 520.0, "y": 900.0}])
        self.assertEqual(len(pins()["routes"]), 2)

        # A reroute put on a link (Shift+right-drag): the same connection, now routed through it.
        connections = gt.connections_of(helper_graph(head))
        with gt.building():
            tree.links.remove(next(l for l in tree.links if l.from_node.name == src and l.to_node.name == other))
            r3 = tree.nodes.new("NodeReroute")
            gt.set_location(r3, (300.0, -100.0))
            tree.links.new(node_of(tree, src).outputs[0], r3.inputs[0])
            tree.links.new(r3.outputs[0], node_of(tree, other).inputs["strands"])
        self.assertTrue(gt.sync_from_tree(tree))
        self.assertEqual(gt.pin_of(r3), "pin3")
        self.assertEqual(gt.connections_of(helper_graph(head)), connections)
        self.assertIn({"from": src, "to": other, "input": "strands", "via": ["pin3"]}, pins()["routes"])
        self.assertIn({"id": "pin3", "x": 300.0, "y": 100.0}, pins()["points"])
        settle(head)
        self.assertEqual(rt.last["serial"], serial)  # nothing evaluated
        self.assertEqual(call("undo_state")["undoDepth"], depth)  # no undo step

        # Another output plugged into the bundle's reroute: both links through it come from there.
        tree = self.tree()
        with gt.building():
            tree.links.remove(next(l for l in tree.links if l.to_node == pin_node("pin1")))
            tree.links.new(node_of(tree, other).outputs[0], pin_node("pin1").inputs[0])
        self.assertTrue(gt.sync_from_tree(tree))
        connections = gt.connections_of(helper_graph(head))
        self.assertEqual((connections[(g1, "strands")], connections[(g2, "strands")]), ((other, ""), (other, "")))
        routes = {r["to"]: r for r in pins()["routes"]}
        self.assertEqual((routes[g1]["from"], routes[g1]["via"]), (other, ["pin1", "pin2"]))
        self.assertEqual((routes[g2]["from"], routes[g2]["via"]), (other, ["pin1"]))
        settle(head)
        self.assertEqual(rt.errors, [])
        self.assertIn((other, pin_node("pin1").name, pin_in), tree_links())

        # One its inputs cannot take (the scalp's mesh): refused, the reroute fed as it was.
        tree = self.tree()
        with gt.building():
            tree.links.remove(next(l for l in tree.links if l.to_node == pin_node("pin1")))
            tree.links.new(node_of(tree, "scalp").outputs[0], pin_node("pin1").inputs[0])
        gt.sync_from_tree(tree)
        self.assertTrue(gt.message(head))
        settle(head)
        self.assertEqual(gt.connections_of(helper_graph(head)), connections)
        self.assertIn((other, pin_node("pin1").name, pin_in), tree_links())
        self.assertNotIn(("scalp", pin_node("pin1").name, pin_in), tree_links())
        self.assertEqual(len(pins()["routes"]), 3)

        # A reroute left with no link out routes nothing: the link is gone, the reroute no pin, and it
        # stays as the user left it; a link drawn out of it again makes it a pin again.
        tree = self.tree()
        r2_name = pin_node("pin2").name
        with gt.building():
            tree.links.remove(next(l for l in tree.links if l.from_node.name == r2_name))
        self.assertTrue(gt.sync_from_tree(tree))
        self.assertNotIn((g1, "strands"), gt.connections_of(helper_graph(head)))
        self.assertNotIn("pin2", [p["id"] for p in pins()["points"]])
        settle(head)
        tree = self.tree()
        self.assertIn(r2_name, tree.nodes)
        self.assertEqual(gt.pin_of(tree.nodes[r2_name]), "")
        self.assertIn((pin_node("pin1").name, r2_name, pin_in), tree_links())
        with gt.building():
            tree.links.new(tree.nodes[r2_name].outputs[0], node_of(tree, g1).inputs["strands"])
        self.assertTrue(gt.sync_from_tree(tree))
        self.assertEqual(gt.connections_of(helper_graph(head))[(g1, "strands")], (other, ""))
        self.assertIn({"from": other, "to": g1, "input": "strands", "via": ["pin1", "pin4"]}, pins()["routes"])
        settle(head)
        # Saved in the .groom where Maya reads them.
        path = os.path.join(bu.TMP, "graph_pins.groom")
        groom.save_groom(head, path)
        with open(path, encoding="utf-8") as f:
            self.assertEqual(json.load(f)["graph"]["pins"], pins())

        # The reroutes and the branch deleted, the link closed again: no pins.
        tree = self.tree()
        with gt.building():
            for r in gt.reroutes(tree):
                tree.nodes.remove(r)
            for g in (g1, g2):
                tree.nodes.remove(node_of(tree, g))
            tree.links.new(node_of(tree, src).outputs[0], node_of(tree, other).inputs["strands"])
        self.assertTrue(gt.sync_from_tree(tree))
        settle(head)
        self.assertNotIn("pins", helper_graph(head))
        self.assertEqual(rt.errors, [])
        self.assert_tree_is_graph()

    def test_6b_guides_for_simulation_and_a_guide_cache(self):
        # Simulate > Export Guides for Simulation, then Load Guide Cache: the guides as Alembic
        # curves, read back by a GuideCache node right after the Guides node (again: the same node).
        head = self.head
        rt = groom.runtime(head)
        abc = os.path.join(bu.TMP, "sim_guides.abc")
        scene = bpy.context.scene
        scene.frame_start, scene.frame_end = 1, 2
        with bpy.context.temp_override(active_object=head, object=head):
            self.assertEqual(bpy.ops.groomlab.export_guides_sim(filepath=abc), {"FINISHED"})
            self.assertTrue(os.path.isfile(abc))
            self.assertEqual(bpy.ops.groomlab.load_guide_cache(filepath=abc), {"FINISHED"})
            self.assertEqual(bpy.ops.groomlab.load_guide_cache(filepath=abc), {"FINISHED"})
        caches = [n for n in helper_graph(head)["nodes"] if n["type"] == "GuideCache"]
        self.assertEqual(len(caches), 1)
        node = caches[0]["name"]
        links = helper_graph(head)["connections"]
        self.assertTrue(any(c["to"] == node and c["input"] == "guides" for c in links))
        self.assertTrue(any(c["from"] == node for c in links))
        settle(head)
        self.assertEqual(rt.errors, [])
        self.assertNotIn(node, rt.notes)  # every guide had its curve
        # Back as it was: the node removed (the graph's own undo is the editor's; here by hand).
        with gt.building():
            tree = self.tree()
            tree.nodes.remove(node_of(tree, node))
        gt.sync_from_tree(self.tree())
        settle(head)

    def test_6_view_and_output(self):
        head, tree = self.head, self.tree()
        rt = groom.runtime(head)
        self.assertEqual(bpy.ops.groomlab.graph_view_node(node="interpolate"), {"FINISHED"})
        self.assertEqual(head.groomlab.view_node, "interpolate")
        self.assertTrue(node_of(tree, "interpolate").gl_viewed)
        groom.flush()
        h = process.call("evaluate", session=rt.session, viewNode="interpolate", **groom.preview_args(head))
        self.assertEqual(rt.last["strandCount"], h["strandCount"])
        pos, counts, _, _ = bu.hair_arrays(head.groomlab.hair)
        self.assertEqual(len(counts), h["strandCount"])
        self.assertEqual(bpy.ops.groomlab.graph_view_node(node="interpolate"), {"FINISHED"})  # again: off
        self.assertEqual(head.groomlab.view_node, "")
        # A Scatter viewed: its roots as the overlay's dots (Maya's and the app's), no hair curves.
        scatter = next((n["name"] for n in helper_graph(head)["nodes"] if n.get("type") == "Scatter"), None)
        self.assertIsNotNone(scatter, "hair_basics has a Scatter node")
        if scatter:
            display = importlib.import_module(bu.MODULE + ".display")
            self.assertEqual(bpy.ops.groomlab.graph_view_node(node=scatter), {"FINISHED"})
            settle(head)
            r = groom.evaluate(head, rt)
            self.assertTrue(r.get("viewedRoots"))
            self.assertEqual(len(head.groomlab.hair.data.curves), 0)
            d = process.call("display", session=rt.session, settings=display.settings_for(head, bpy.context.scene), have={})
            self.assertGreater(d["items"]["dots"]["count"], 0)
            self.assertEqual(bpy.ops.groomlab.graph_view_node(node=scatter), {"FINISHED"})  # off
            settle(head)
            groom.evaluate(head, rt)
            self.assertGreater(len(head.groomlab.hair.data.curves), 0)
        # View is refused for a node that gives no strands.
        self.assertEqual(bpy.ops.groomlab.graph_view_node(node="scalp"), {"CANCELLED"})
        # A Clump's Clump Colors: colored by its clumps (its clumpChannel), the view left as it is;
        # again: the colors as they were.
        made, error = graph.add_node(head, "Clump", after="interpolate")
        self.assertFalse(error)
        graph.set_param(head, made, "clumpChannel", "bigClumpId")
        settle(head)
        d = head.groomlab_tools
        d.strand_color = "random"
        self.assertEqual(bpy.ops.groomlab.graph_clump_colors(node="interpolate"), {"FINISHED"})
        self.assertEqual(d.strand_color_source, "guideRegions@interpolate")
        self.assertEqual(bpy.ops.groomlab.graph_clump_colors(node="interpolate"), {"FINISHED"})
        self.assertEqual(d.strand_color, "random")
        self.assertFalse(gt.clump_colored(head, node_of(self.tree(), made)))
        self.assertEqual(bpy.ops.groomlab.graph_clump_colors(node=made), {"FINISHED"})
        # Its own clumps, named ("<channel>@<node>", #77).
        self.assertEqual((d.strand_color, d.strand_color_source, head.groomlab.view_node), ("clump", "bigClumpId@" + made, ""))
        self.assertTrue(gt.clump_colored(head, node_of(self.tree(), made)))
        self.assertEqual(bpy.ops.groomlab.graph_clump_colors(node=made), {"FINISHED"})
        self.assertEqual((d.strand_color, head.groomlab.view_node), ("random", ""))
        # Color by Channel: a channel as the node leaves it, from the node's last result (the
        # core's list and source, "<channel>@<node>"); again: the colors as they were.
        ge.result_channels(head, made)
        ge._run_deferred()  # the helper's node_status, fetched outside drawing
        self.assertIn(("bigClumpId", "strand"), ge.result_channels(head, made))
        self.assertEqual(bpy.ops.groomlab.graph_color_by_channel(node=made, channel="bigClumpId"), {"FINISHED"})
        self.assertEqual((d.strand_color, d.strand_color_source), ("attribute", "bigClumpId@" + made))
        self.assertEqual(ge.channel_colored(head, made), "bigClumpId")
        self.assertEqual(ge.channel_colored(head, "interpolate"), "")
        self.assertEqual(bpy.ops.groomlab.graph_color_by_channel(node=made, channel="bigClumpId"), {"FINISHED"})
        self.assertEqual(d.strand_color, "random")
        # Issue #77: a second Clump after it on the same channel; each one's button lights alone,
        # and a bare channel (grooms from before) lights the last one writing it.
        later, error = graph.add_node(head, "Clump", after=made)
        self.assertFalse(error)
        graph.set_param(head, later, "clumpChannel", "bigClumpId")
        settle(head)
        self.assertEqual(bpy.ops.groomlab.graph_clump_colors(node=made), {"FINISHED"})
        self.assertTrue(gt.clump_colored(head, node_of(self.tree(), made)))
        self.assertFalse(gt.clump_colored(head, node_of(self.tree(), later)))
        settle(head)
        self.assertEqual(bpy.ops.groomlab.graph_clump_colors(node=later), {"FINISHED"})
        self.assertEqual(d.strand_color_source, "bigClumpId@" + later)
        self.assertTrue(gt.clump_colored(head, node_of(self.tree(), later)))
        self.assertFalse(gt.clump_colored(head, node_of(self.tree(), made)))
        d.strand_color_source = "bigClumpId"
        self.assertTrue(gt.clump_colored(head, node_of(self.tree(), later)))
        self.assertFalse(gt.clump_colored(head, node_of(self.tree(), made)))
        # Renamed: the source naming it follows.
        d.strand_color_source = "bigClumpId@" + later
        gt.follow_renamed(head, None, later, "laterClump")
        self.assertEqual(d.strand_color_source, "bigClumpId@laterClump")
        d.strand_color = "solid"
        graph.remove_node(head, later)
        graph.remove_node(head, made)
        settle(head)
        # A Braid's Show Tubes (where a Clump has Clump Colors): its section tubes drawn in the viewport
        # (the display's braidTubes item: a solid surface, each section its own color), the view and
        # the graph left as they are; again: off. A rename takes the name along, a delete drops it.
        display = importlib.import_module(bu.MODULE + ".display")
        braid, error = graph.add_node(head, "Braid", after="interpolate")
        self.assertFalse(error)
        size = max(head.dimensions) * 100.0  # (the groom's centimeters)
        graph.set_param(head, braid, "region", 0.3 * size)
        graph.set_param(head, braid, "width", 0.08 * size)
        settle(head)
        groom.evaluate(head, rt)
        self.assertEqual(d.braid_tubes, "")
        self.assertFalse(gt.braid_tubes_shown(head, node_of(self.tree(), braid)))
        self.assertEqual(bpy.ops.groomlab.graph_braid_tubes(node="interpolate"), {"CANCELLED"})  # no such button there
        self.assertEqual(d.braid_tubes, "")

        def shown_tubes():
            r = process.call("display", session=rt.session, settings=display.settings_for(head, bpy.context.scene), have={})
            return r, r["items"]["braidTubes"]

        self.assertFalse(shown_tubes()[1]["shown"])
        before = helper_graph(head)
        strands = rt.last["strandCount"]
        self.assertEqual(bpy.ops.groomlab.graph_braid_tubes(node=braid), {"FINISHED"})
        self.assertEqual((d.braid_tubes, head.groomlab.view_node), (braid, ""))
        self.assertTrue(gt.braid_tubes_shown(head, node_of(self.tree(), braid)))
        self.assertFalse(gt.braid_tubes_shown(head, node_of(self.tree(), "interpolate")))
        self.assertEqual(helper_graph(head), before)  # display only: the graph as it was
        self.assertEqual(display.settings_for(head, bpy.context.scene).get("braidTubes"), braid)
        r, tubes = shown_tubes()
        self.assertTrue(tubes["shown"])
        self.assertEqual(tubes["primitive"], "triangles")
        self.assertTrue(tubes["perVertexColors"])
        self.assertGreater(tubes["vertexCount"], 0)
        # What the viewport draws of it: lit, in the sections' colors, with the scene's depth.
        display.take_display(head, r)
        entry = next(e for e in display.draw_list(head) if e[0] == "braidTubes")
        self.assertEqual(entry[1], "triangles")
        self.assertEqual(entry[4].shape, (tubes["vertexCount"], 4))
        self.assertGreaterEqual(len({tuple(c) for c in display.state(head).items["braidTubes"].colors[:, :3].round(3).tolist()}), 3)
        self.assertEqual((entry[7], entry[8]), (False, True))  # not pulled over the hair; depth tested
        self.assertIn("braidTubes", display.SOLID)
        self.assertEqual(rt.last["strandCount"], strands)
        # The Braid's own params edited while its tubes show (inflate, flatness): the viewport asks
        # for the display again (draw()'s test: the evaluation's serial moved on) and the tubes it
        # then holds are other ones, as many points.
        gd = display.state(head)
        for param, value in (("inflate", 1.0), ("flatness", 0.7)):
            display.refresh(head)
            self.assertFalse(gd.dirty or gd.serial != rt.serial)
            held = gd.items["braidTubes"].positions.copy()
            graph.set_param(head, braid, param, value)
            settle(head)
            self.assertTrue(gd.dirty or gd.serial != rt.serial, param)  # the viewport's next draw refreshes
            display.refresh(head)
            now = gd.items["braidTubes"].positions
            self.assertEqual(now.shape, held.shape, param)
            self.assertGreater(float(abs(now - held).max()), 1e-4 * size / 100.0, param)
        graph.set_param(head, braid, "inflate", 0.5)
        graph.set_param(head, braid, "flatness", 0.3)
        settle(head)
        self.assertEqual(bpy.ops.groomlab.graph_braid_tubes(node=braid), {"FINISHED"})  # again: off
        self.assertEqual(d.braid_tubes, "")
        self.assertFalse(gt.braid_tubes_shown(head, node_of(self.tree(), braid)))
        self.assertFalse(shown_tubes()[1]["shown"])
        # Renamed (the helper's graph first, as the tree's sync does), the name follows; a name that
        # is no Braid node shows nothing; deleted, its name goes.
        self.assertEqual(bpy.ops.groomlab.graph_braid_tubes(node=braid), {"FINISHED"})
        process.call("edit_graph", session=rt.session, op="rename_node", name=braid, newName="plait")
        gt.follow_braid_tubes(head, old=braid, new="plait")
        self.assertEqual(d.braid_tubes, "plait")
        graph.refresh(head, rt)
        settle(head)
        self.assertTrue(gt.braid_tubes_shown(head, node_of(self.tree(), "plait")))
        d.braid_tubes = "plait\ninterpolate"
        self.assertFalse(gt.braid_tubes_shown(head, node_of(self.tree(), "interpolate")))
        graph.remove_node(head, "plait")
        self.assertEqual(d.braid_tubes, "")
        settle(head)
        # Set as Output.
        output = helper_graph(head)["output"]
        self.assertEqual(bpy.ops.groomlab.graph_set_output(node="interpolate"), {"FINISHED"})
        self.assertEqual(helper_graph(head)["output"], "interpolate")
        self.assertTrue(node_of(self.tree(), "interpolate").gl_is_output)
        bpy.ops.groomlab.graph_set_output(node=output)
        self.assert_tree_is_graph()
        # Bypass (B).
        self.assertEqual(bpy.ops.groomlab.graph_bypass(node="interpolate"), {"FINISHED"})
        self.assertTrue(node_of(self.tree(), "interpolate").mute)
        bpy.ops.groomlab.graph_bypass(node="interpolate")
        self.assertFalse(node_of(self.tree(), "interpolate").mute)
        # Evaluate: render only (the preview skips it), then always again; kept in the graph.
        def evaluation():
            return next(n for n in helper_graph(head)["nodes"] if n["name"] == "interpolate").get("evaluation")
        self.assertEqual(bpy.ops.groomlab.graph_evaluation(node="interpolate", mode="renderOnly"), {"FINISHED"})
        self.assertEqual(evaluation(), "renderOnly")
        settle(head)
        self.assertEqual(node_of(self.tree(), "interpolate").gl_evaluation, "renderOnly")
        self.assertEqual(bpy.ops.groomlab.graph_evaluation(node="interpolate", mode="always"), {"FINISHED"})
        self.assertIsNone(evaluation())
        settle(head)
        self.assertEqual(node_of(self.tree(), "interpolate").gl_evaluation, "always")
        self.assertEqual(rt.errors, [])

    def test_7_upgrade(self):
        testhooks = os.environ.get("GROOMLAB_HELPER_TESTHOOKS", "")
        if not testhooks or not os.path.isfile(testhooks):
            self.skipTest("groomlab-helper-testhooks not built")
        head = self.head
        os.environ["GROOMLAB_HELPER"] = testhooks
        try:
            process.shutdown()
            gt.reset_for_another_helper()
            rt = groom.ensure(head)
            data = helper_graph(head)
            out = data["output"]
            feeder = next(c for c in data["connections"] if c["to"] == out)
            data["nodes"].append({"name": "lift", "type": "TestCApiLift", "version": 1, "params": {"lift": 1.0},
                                  "ui": {"x": 100.0, "y": 300.0}})
            data["connections"] = [c for c in data["connections"] if c is not feeder]
            data["connections"] += [{"from": feeder["from"], "to": "lift", "input": "strands"},
                                    {"from": "lift", "to": out, "input": feeder["input"]}]
            process.call("set_graph", session=rt.session, graph=data)
            graph.refresh(head)
            tree = self.tree()
            lift = node_of(tree, "lift")
            self.assertIsNotNone(lift)
            self.assertTrue(lift.gl_outdated)
            self.assertEqual(lift.gl_version, 1)
            log = []
            ge.draw_node_panel(PanelLayout(log), bpy.context, lift)
            self.assertIn(("operator", "groomlab.graph_upgrade_node"), log)
            self.assertEqual(bpy.ops.groomlab.graph_upgrade_node(node="lift"), {"FINISHED"})
            spec = process.call("node_spec", session=rt.session, node="lift")["spec"]
            self.assertFalse(spec["outdated"])
            self.assertEqual(next(n for n in helper_graph(head)["nodes"] if n["name"] == "lift")["version"], 2)
            lift = node_of(self.tree(), "lift")
            self.assertFalse(lift.gl_outdated)
            log = []
            ge.draw_node_panel(PanelLayout(log), bpy.context, lift)
            self.assertNotIn(("operator", "groomlab.graph_upgrade_node"), log)
            # Edit > Upgrade Nodes: every outdated one at once.
            data = helper_graph(head)
            for n in data["nodes"]:
                if n["name"] == "lift":
                    n["version"] = 1
            process.call("set_graph", session=rt.session, graph=data)
            graph.refresh(head)
            self.assertTrue(node_of(self.tree(), "lift").gl_outdated)
            self.assertEqual(bpy.ops.groomlab.graph_upgrade_nodes(), {"FINISHED"})
            self.assertEqual(next(n for n in helper_graph(head)["nodes"] if n["name"] == "lift")["version"], 2)
            self.assertFalse(node_of(self.tree(), "lift").gl_outdated)
            settle(head)
            self.assertEqual(groom.runtime(head).errors, [])
        finally:
            os.environ.pop("GROOMLAB_HELPER", None)
            process.shutdown()
            gt.reset_for_another_helper()

    def test_8_editor_ui(self):
        """The node editor's header, menus and sidebar draw (into checking stand-in layouts, as a
        node editor showing the graph would draw them): every property and operator they name exists."""
        tree = self.tree()
        if tree is None or not len(tree.nodes):
            graph.refresh(self.head)
            tree = self.tree()
        space = type("Space", (), {"type": "NODE_EDITOR", "tree_type": gt.TREE, "edit_tree": tree, "node_tree": tree})()
        ctx = type("Context", (), {"space_data": space, "scene": bpy.context.scene, "active_object": self.head,
                                   "window_manager": bpy.context.window_manager, "preferences": bpy.context.preferences,
                                   "region": None})()
        self.assertEqual(ge.editor_tree(ctx), tree)
        node = node_of(tree, "clump")
        for n in tree.nodes:
            n.select = n == node
        tree.nodes.active = node
        log = []

        def holder():
            return type("Holder", (), {"layout": PanelLayout(log)})()
        ge.draw_header(holder(), ctx)
        ge.draw_context_menu(holder(), ctx)
        for cls in (ge.GROOMLAB_MT_graph_edit, ge.GROOMLAB_MT_graph_presets,
                    ge.GROOMLAB_PT_graph_node, ge.GROOMLAB_PT_graph_groom, ge.GROOMLAB_PT_graph_presets):
            if hasattr(cls, "poll"):
                self.assertTrue(cls.poll(ctx), cls)
            cls.draw(holder(), ctx)
        for key in [k for k in gu._submenus if k.startswith(("node/", "presets/"))]:  # the submenus (Evaluate, presets)
            gu.draw_prepared(PanelLayout(log), gu._submenus[key][1])
        ops = {entry[1] for entry in log if entry[0] == "operator"}
        for op in ("groomlab.graph_set_output", "groomlab.graph_view_node", "groomlab.graph_bypass",
                   "groomlab.graph_evaluation", "groomlab.graph_duplicate", "groomlab.graph_tidy", "groomlab.graph_reload",
                   "groomlab.graph_preset", "groomlab.graph_group", "groomlab.graph_copy", "groomlab.graph_paste"):
            self.assertIn(op, ops)
        self.assertIn(("menu", "GROOMLAB_MT_graph_presets"), log)
        self.assertIn(("menu", "GROOMLAB_MT_graph_edit"), log)
        self.assertIn("p_strength", {entry[1] for entry in log if entry[0] == "prop"})
        # The 3D view's GroomLab tab still draws; presets and the graph are the editor's alone (no
        # Presets or Graph panel in the 3D view's sidebar, as Maya keeps them out of Groom Tools).
        self.assertIn(("operator", "groomlab.update"), bu.draw_panels())
        view3d = [c for c in bpy.types.Panel.__subclasses__()
                  if getattr(c, "bl_space_type", "") == "VIEW_3D" and getattr(c, "bl_category", "") == "GroomLab"]
        self.assertTrue(view3d)
        for c in view3d:
            self.assertNotIn(c.bl_label, ("Presets", "Graph"), c)
        self.assertFalse(hasattr(bpy.types, "VIEW3D_PT_groomlab_presets") or hasattr(bpy.types, "VIEW3D_PT_groomlab_graph"))
        self.assertEqual(bpy.ops.groomlab.graph_open(), {"FINISHED"})  # no interface here: the tree is made

    def test_8c_node_status_overlay(self):
        """The overlay's status on the headers (the redesign's badges, as Maya's cards): no category dot
        (the node's color carries it, as Maya's filled headers), and in the header row a warning triangle for a
        note, the cook time (muted, yellow from 10 ms) and the View eye; an error keeps its red "!".
        Drawn into stand-in blf and gpu modules (a headless Blender draws nothing)."""
        import types
        self.assertEqual(ge.SLOW_MS, 10.0)
        self.assertIsNone(ge.time_text(0.01))
        self.assertEqual(ge.time_text(3.24), "3.2 ms")
        self.assertEqual(ge.time_text(24.4), "24 ms")
        self.assertEqual(ge.time_color(9.9), ge.MUTED)
        self.assertEqual(ge.time_color(10.0), ge.WARNING)
        self.assertEqual(ge.header_badges("a", {}, {"a": "does nothing"}, {"a": 12.0}, True),
                         [("warning", "does nothing"), ("time", "12 ms", ge.WARNING), ("view",)])
        self.assertEqual(ge.header_badges("a", {"a": "failed"}, {"a": "note"}, {}, False), [])  # the error's "!" instead
        tree = self.tree()
        if tree is None or not len(tree.nodes):
            graph.refresh(self.head)
            tree = self.tree()
        node = node_of(tree, "interpolate")
        self.assertEqual(node.draw_label(), node.name)
        names = [n.gl_name for n in tree.nodes if gt.ours(n)]
        slow, noted, failed = "interpolate", next(n for n in names if n not in ("interpolate", "scalp")), "scalp"

        class Shown(object):  # a node as the editor draws it: laid out, View on for `slow`
            def __init__(self, n):
                self._n = n

            def __getattr__(self, name):
                return getattr(self._n, name)
            dimensions = (140.0, 100.0)
            hide = False

            @property
            def gl_viewed(self):
                return self._n.gl_name == slow
        shown = types.SimpleNamespace(nodes=[Shown(n) for n in tree.nodes], gl_scalp=self.head)
        drawn, colors = [], []
        blf = types.SimpleNamespace(size=lambda f, s: None, color=lambda f, *c: None, position=lambda f, x, y, z: None,
                                    draw=lambda f, s: drawn.append(s), dimensions=lambda f, s: (6.0 * len(s), 8.0))
        shader = types.SimpleNamespace(uniform_float=lambda name, c: colors.append(tuple(round(v, 3) for v in c)))
        gpu = types.SimpleNamespace(shader=types.SimpleNamespace(from_builtin=lambda name: shader),
                                    state=types.SimpleNamespace(blend_set=lambda mode: None))
        batch = types.SimpleNamespace(batch_for_shader=lambda *a, **k: types.SimpleNamespace(draw=lambda s: None))
        view2d = types.SimpleNamespace(view_to_region=lambda x, y, clip=False: (x + 20000.0, y + 20000.0))
        context = types.SimpleNamespace(region=types.SimpleNamespace(view2d=view2d, width=40000, height=40000),
                                        preferences=bpy.context.preferences)
        saved = {k: sys.modules.get(k) for k in ("blf", "gpu", "gpu_extras.batch")}
        patched = {"bpy": ge.bpy, "editor_tree": ge.editor_tree, "node_errors": ge.node_errors,
                   "node_notes": ge.node_notes, "_node_times": ge._node_times}
        sys.modules.update({"blf": blf, "gpu": gpu, "gpu_extras.batch": batch})
        ge.bpy = types.SimpleNamespace(context=context)
        ge.editor_tree = lambda ctx: shown
        ge.node_errors = lambda scalp: {failed: "it failed"}
        ge.node_notes = lambda scalp: {noted: "does nothing as set", failed: "a note too"}
        ge._node_times = lambda scalp: {slow: 24.0, noted: 3.24}
        try:
            ge._draw_overlay_now()
        finally:
            for k, v in saved.items():
                if v is None:
                    sys.modules.pop(k, None)
                else:
                    sys.modules[k] = v
            for k, v in patched.items():
                setattr(ge, k, v)
        self.assertIn("24 ms", drawn)
        self.assertIn("3.2 ms", drawn)
        self.assertEqual(drawn.count("!"), 2)  # the note's triangle, the error's corner (not its note)
        rounded = lambda c: tuple(round(v, 3) for v in c)
        self.assertIn(rounded(ge.WARNING), colors)
        self.assertIn(rounded(ge.FOCUS), colors)
        self.assertIn(rounded(ge.ERROR), colors)
        accent = rounded(gt._rgb(gt.CATEGORY_COLORS[gt.category_of(node.gl_type)]))
        self.assertNotIn(accent, colors)  # no category dot: the node's color says it

    def test_8d_canvas_lays_the_graph_out_as_the_app(self):
        """The drawn canvas (graph_canvas.py) lays the tree's nodes out as the app's node_graph.cpp
        does (176 wide, a 28 header, 18 a port row), where Blender's view puts them; its hit tests
        find the cards and the header toggles. A rebuilt tree's nodes come in unpicked (Blender
        makes a new node picked), and a ramp's curve is a drawn item of its own."""
        import types
        canvas = importlib.import_module(bu.MODULE + ".graph_canvas")
        drawn = importlib.import_module(bu.MODULE + ".drawn")
        gt.remove_tree(self.head)
        tree = gt.rebuild(self.head)  # (every node new)
        self.assertFalse([n.name for n in tree.nodes if n.select])
        ox, oy, zoom = 100.0, 900.0, 1.5
        view2d = types.SimpleNamespace(view_to_region=lambda x, y, clip=False: (ox + x * zoom, oy + y * zoom))
        region = types.SimpleNamespace(width=2000, height=1200, view2d=view2d)
        g = canvas.Graph(bpy.context, region, tree)
        self.assertGreater(g.ui, 0.0)
        self.assertAlmostEqual(g.k, zoom * g.ui, 5)
        ours = [n for n in tree.nodes if gt.ours(n)]
        self.assertEqual(len(g.boxes), len(ours))
        for box in g.boxes:
            node = box.node
            x, y, w, h = box.rect
            gx, gy = gt.get_location(node)
            self.assertAlmostEqual(x, ox + gx * g.k, 3)
            self.assertAlmostEqual(y + h, oy + gy * g.k, 3)  # (the location is the card's top left)
            # Leave one more button for Clump Colors, Guide Regions or Show Tubes.
            own = node.gl_type in ("Clump", "Interpolate") or gt.shows_tubes(node)
            self.assertAlmostEqual(w, (canvas.NODE_W + (canvas.CLUMP_W if own else 0.0)) * g.k, 3)
            rows = max(len(box.inputs), len(box.outputs), 1) + (1 if box.type_row else 0)
            self.assertAlmostEqual(h, (canvas.HEADER + 2 * canvas.PAD + rows * canvas.ROW) * g.k, 3)
            for i, (_s, (px, py)) in enumerate(box.inputs):
                self.assertAlmostEqual(px, x, 3)
                self.assertAlmostEqual(py, y + h - (canvas.HEADER + canvas.PAD + canvas.ROW * (i + 0.5)) * g.k, 3)
            names = [t[0] for t in box.toggles]
            self.assertEqual(names[-1], "bypass")  # (the header's corner, as the app's)
            if node.gl_type == "Clump":
                self.assertEqual(names, ["clump", "inputs", "view", "bypass"])
            self.assertIs(g.box_at(x + w / 2, y + h / 2), box)
            r = dict(box.toggles)["bypass"]
            self.assertEqual(g.toggle_at(r[0] + r[2] / 2, r[1] + r[3] / 2), (box, "bypass"))
        self.assertIsNone(g.box_at(ox - 5000, oy + 5000))
        # Every wire's ends: an output on a card's right edge, an input on another's left.
        for link in tree.links:
            a = g.socket_point(link.from_node, link.from_socket, True)
            b = g.socket_point(link.to_node, link.to_socket, False)
            points = canvas._wire_points(a, b, g.k)
            self.assertAlmostEqual(points[0][0], a[0], 3)
            self.assertAlmostEqual(points[-1][1], b[1], 3)
        # The theme's graph colors (Charcoal's): every category a color.
        t = canvas.theme()
        for node in ours:
            self.assertEqual(len(canvas._category_color(t, node)), 4)
        rec = drawn.DrawnLayout("column")
        rec.template_curve_mapping(tree, "name")
        self.assertEqual(rec.children[-1].kind, "curve")

    def test_8e_canvas_wires_cuts_and_searches(self):
        """The canvas' editing (graph_canvas.py): a wire dragged from an output onto an input wires
        them (the graph takes it), one picked up from an input and dropped on the canvas goes, a
        cut's path across a wire finds it, and the node search finds a type by part of its name."""
        import types
        canvas = importlib.import_module(bu.MODULE + ".graph_canvas")
        tree = gt.rebuild(self.head)
        view2d = types.SimpleNamespace(view_to_region=lambda x, y, clip=False: (100.0 + x, 900.0 + y))
        region = types.SimpleNamespace(width=4000, height=2000, view2d=view2d)

        def graph():
            return canvas.Graph(bpy.context, region, tree)

        self.assertTrue(canvas.compatible("Strands", "Strands"))
        self.assertTrue(canvas.compatible("Curves", "Guides"))
        self.assertFalse(canvas.compatible("Strands", "Guides"))
        self.assertFalse(canvas.compatible("Mesh", "Strands"))
        self.assertTrue(canvas.compatible("Value", "Field"), "a number on every strand (the core's portTypesMatch)")
        self.assertFalse(canvas.compatible("Field", "Value"))
        self.assertTrue(canvas.compatible("Field", "Value", out=False), "dragged from a Field input")
        link = next(l for l in tree.links if canvas._port_type(l.from_socket) == "Strands"
                    and l.to_node.bl_idname != "NodeReroute")
        source, target, into = link.from_node.name, link.to_node.name, link.to_socket.identifier
        g = graph()
        # Picked up from its input and dropped on the empty canvas: the wire goes.
        at = g.socket_point(link.to_node, link.to_socket, False)
        canvas._start_wire(tree, g, g.port_at(*at), *at)
        self.assertEqual(canvas._wire["picked"], link)
        self.assertIsNone(canvas._drop_wire(bpy.context, tree, g, at[0] - 3000, at[1] + 1500, True))
        canvas._wire.clear()
        self.assertFalse([l for l in tree.links if l.to_node.name == target and l.to_socket.identifier == into])
        gt.sync_from_tree(tree)
        self.assertFalse([c for c in helper_graph(self.head)["connections"] if c["to"] == target and c["input"] == into])
        # Dragged from the output onto the input: wired again, in the graph too.
        g = graph()
        out = g.by_name[source].outputs[0][1]
        dest = next(p for s, p in g.by_name[target].inputs if s.identifier == into)
        canvas._start_wire(tree, g, g.port_at(*out, inputs=False), *out)
        self.assertIsNone(canvas._drop_wire(bpy.context, tree, g, dest[0] + 2, dest[1] - 2, True))
        canvas._wire.clear()
        gt.sync_from_tree(tree)
        self.assertIn((source, target, into), {(c["from"], c["to"], c["input"]) for c in helper_graph(self.head)["connections"]})
        # A cut across it finds it; one beside it finds nothing.
        g = graph()
        a = g.socket_point(tree.nodes[source], tree.nodes[source].outputs[0], True)
        b = g.socket_point(tree.nodes[target], tree.nodes[target].inputs[into], False)
        wire = canvas._wire_points(a, b, g.k)
        p, q = wire[len(wire) // 2 - 1], wire[len(wire) // 2 + 1]
        mid = ((p[0] + q[0]) / 2, (p[1] + q[1]) / 2)
        nx, ny = -(q[1] - p[1]), q[0] - p[0]  # across the wire there
        n = max((nx * nx + ny * ny) ** 0.5, 1e-6)
        hits = canvas._links_crossing(g, [(mid[0] + 20 * nx / n, mid[1] + 20 * ny / n), (mid[0] - 20 * nx / n, mid[1] - 20 * ny / n)])
        self.assertIn((source, target), {(l.from_node.name, l.to_node.name) for l in hits})
        self.assertFalse(canvas._links_crossing(g, [(-9000, -9000), (-8000, -9100)]))
        # The search: part of a name finds it, its own name first.
        items = [("Width", "Shape", "x", {}), ("Noise", "Shape", "y", {}), ("Frizz Noise", "Shape", "z", {})]
        self.assertEqual([i[0] for i in canvas._matches(items, "noi")], ["Noise", "Frizz Noise"])
        self.assertEqual([i[0] for i in canvas._matches(items, "shape wid")], ["Width"])

    def test_8ea_canvas_node_buttons_add_their_node(self):
        """Issue 162: the top bar's node buttons (node_catalog.h quickNodeTypes, each spec's
        "quick"), before Blender Nodes, each with its glyph; a click adds its node after the selected
        one, wired into its chain, as GroomLab's Add Node does."""
        import os
        import types
        canvas = importlib.import_module(bu.MODULE + ".graph_canvas")
        uikit = importlib.import_module(bu.MODULE + ".uikit")
        tree = gt.rebuild(self.head)
        quick = canvas.quick_types()
        self.assertEqual(quick[:3], ["Scatter", "Interpolate", "Clump"])
        self.assertIn("Curl", quick)
        region = types.SimpleNamespace(width=2000, height=1200)
        bar, button = canvas._top_bar_rects(region, 1.0)
        rects = canvas.quick_rects(region, 1.0)
        self.assertEqual([t for t, _r in rects], quick)
        for op_type, r in rects:
            self.assertTrue(uikit.contains(bar, r[0] + r[2] / 2, r[1] + r[3] / 2), op_type)
            self.assertLess(r[0] + r[2], button[0], op_type)
            self.assertTrue(os.path.isfile(os.path.join(uikit.ICON_DIR, "ui_node_%s.png" % op_type)), op_type)
        width = next(n for n in tree.nodes if gt.ours(n) and n.gl_type == "Width")
        after = width.gl_name
        canvas._select_only(tree, [width])
        tree.nodes.active = width
        before = {n["name"] for n in helper_graph(self.head)["nodes"]}
        made = canvas.add_quick(bpy.context, tree, region, "Curl")
        data = helper_graph(self.head)
        self.assertEqual({n["name"] for n in data["nodes"]} - before, {made})
        self.assertEqual(next(n["type"] for n in data["nodes"] if n["name"] == made), "Curl")
        self.assertIn((after, made), {(c["from"], c["to"]) for c in data["connections"]})
        node = node_of(gt.tree_of(self.head), made)
        self.assertIsNotNone(node, "the tree follows")
        self.assertTrue(node.select)
        graph.remove_node(self.head, made)
        gt.flush()

    def test_8eb_canvas_search_offers_a_new_script_node(self):
        """The node search (Tab, right-click) offers New Script Node, as Add Node does: picked, a
        script node from the template where the search was opened, its text blocks open."""
        import types
        canvas = importlib.import_module(bu.MODULE + ".graph_canvas")
        tree = gt.rebuild(self.head)
        view2d = types.SimpleNamespace(view_to_region=lambda x, y, clip=False: (100.0 + x, 900.0 + y),
                                       region_to_view=lambda x, y: (x - 100.0, y - 900.0))
        region = types.SimpleNamespace(width=4000, height=2000, view2d=view2d)
        space = types.SimpleNamespace(type="NODE_EDITOR", tree_type=gt.TREE, edit_tree=tree, node_tree=tree)
        context = types.SimpleNamespace(space_data=space, region=region, preferences=bpy.context.preferences)
        items = canvas._node_items(context)
        found = canvas._matches(items, "new script")
        self.assertTrue(found)
        self.assertEqual(found[0][:3], ("New Script Node", "Scripts", canvas.SCRIPT_ITEM))
        canvas._search.clear()
        before = {n["name"] for n in helper_graph(self.head)["nodes"]}
        node = canvas._add_node(context, found[0], (600.0, 700.0))
        self.assertIsNotNone(node)
        data = helper_graph(self.head)
        made = {n["name"] for n in data["nodes"]} - before
        self.assertEqual(made, {node.gl_name})
        self.assertEqual(next(n["type"] for n in data["nodes"] if n["name"] == node.gl_name), "Script")
        graph.remove_node(self.head, node.gl_name)
        gt.flush()

    def test_8f_canvas_pins_backdrops_and_compounds(self):
        """The canvas' double-click (graph_canvas.double_click): on a wire a pin, the wire through it
        and the graph keeping it; on a Compound its nodes back in the graph. A drag carries a
        selected backdrop's nodes (Blender keeps node locations in the editor's space), and its
        corner grip is hit."""
        import types
        canvas = importlib.import_module(bu.MODULE + ".graph_canvas")
        tree = gt.rebuild(self.head)
        view2d = types.SimpleNamespace(view_to_region=lambda x, y, clip=False: (100.0 + x, 900.0 + y))
        region = types.SimpleNamespace(width=4000, height=2000, view2d=view2d)

        def graph():
            return canvas.Graph(bpy.context, region, tree)

        g = graph()
        link = next(l for l in tree.links if canvas._port_type(l.from_socket) == "Strands"
                    and l.from_node.bl_idname != "NodeReroute" and l.to_node.bl_idname != "NodeReroute")
        source, target, into = link.from_node.name, link.to_node.name, link.to_socket.identifier
        a = g.socket_point(link.from_node, link.from_socket, True)
        b = g.socket_point(link.to_node, link.to_socket, False)
        wire = canvas._wire_points(a, b, g.k)
        mid = wire[len(wire) // 2]
        self.assertEqual(g.wire_at(*mid), link)
        before = len(gt.reroutes(tree))
        self.assertEqual(canvas.double_click(bpy.context, g, *mid), "pin")
        pins = gt.reroutes(tree)
        self.assertEqual(len(pins), before + 1)
        pin = [p for p in pins if p.select][0]
        self.assertEqual([(l.from_node.name, l.to_node.name) for l in tree.links if l.to_node == pin], [(source, pin.name)])
        self.assertEqual([(l.from_node.name, l.to_node.name) for l in tree.links if l.from_node == pin], [(pin.name, target)])
        gt.sync_from_tree(tree)
        data = gt.push_positions(self.head, tree)
        self.assertIn((source, target, into), {(c["from"], c["to"], c["input"]) for c in data["connections"]})
        self.assertTrue((data.get("pins") or {}).get("routes"), "the wire's pin is in the graph")
        # A backdrop: its grip resizes, a drag of it carries its nodes.
        for n in tree.nodes:
            n.select = n.name in ("scalp", "guides")
        frame = tree.nodes.new("NodeFrame")
        frame.shrink = False
        frame.width, frame.height = 400.0, 300.0
        x0, y0 = gt.get_location(tree.nodes["scalp"])
        gt.set_location(frame, (x0 - 20.0, y0 + 40.0))
        tree.nodes["scalp"].parent = frame
        for n in tree.nodes:
            n.select = n == frame
        g = graph()
        r = dict((f, rr) for f, rr in g.frames)[frame]
        self.assertEqual(g.grip_at(r[0] + r[2] - 3, r[1] + 3), frame)
        self.assertIsNone(g.grip_at(r[0] + 3, r[1] + 3))
        carried = canvas._carried(tree)
        self.assertIn(frame, carried)
        self.assertIn(tree.nodes["scalp"], carried)
        self.assertNotIn(tree.nodes["guides"], carried)
        tree.nodes.remove(frame)
        # A Compound double-clicked: its nodes back in the graph.
        self.assertEqual(bpy.ops.groomlab.graph_group(names="frizzNoise,width"), {"FINISHED"})
        self.assertIn("Compound", {n["type"] for n in helper_graph(self.head)["nodes"]})
        tree = gt.tree_of(self.head)
        compound = next(n for n in tree.nodes if getattr(n, "gl_type", "") == "Compound")
        g = graph()
        box = g.by_name[compound.name]
        cname = compound.gl_name
        x, y, w, h = box.rect
        self.assertEqual(canvas.double_click(bpy.context, g, x + w / 2, y + 4), "open")
        # (into it: its nodes in the tree; test_8h goes on from there)
        self.assertEqual(gt.scope_of(self.head), cname)
        self.assertTrue({"frizzNoise", "width"} <= {n.gl_name for n in gt.tree_of(self.head).nodes if gt.ours(n)})
        gt.leave_compound(self.head)
        importlib.import_module(bu.MODULE + ".graph").ungroup(self.head, cname)
        nodes = helper_graph(self.head)["nodes"]
        self.assertNotIn("Compound", {n["type"] for n in nodes})
        self.assertTrue({"frizzNoise", "width"} <= {n["name"] for n in nodes})

    def test_8h_inside_a_compound(self):
        """Going into a Compound (double-click, I) shows its graph in the tree, edited there and
        written back into the whole graph; U (or the path bar) comes back out; Promote to Compound
        shows an inner param on it. The 3D view's node list keeps the whole graph."""
        import types
        canvas = importlib.import_module(bu.MODULE + ".graph_canvas")
        tree = gt.rebuild(self.head)
        names = [n.gl_name for n in tree.nodes if gt.ours(n) and n.gl_type not in ("Scalp",)][1:3]
        self.assertEqual(bpy.ops.groomlab.graph_group(names=",".join(names)), {"FINISHED"})
        tree = gt.tree_of(self.head)
        compound = next(n for n in tree.nodes if getattr(n, "gl_type", "") == "Compound").gl_name
        view2d = types.SimpleNamespace(view_to_region=lambda x, y, clip=False: (100.0 + x, 900.0 + y))
        region = types.SimpleNamespace(width=4000, height=2000, view2d=view2d)
        g = canvas.Graph(bpy.context, region, tree)
        x, y, w, h = g.by_name[compound].rect
        self.assertEqual(canvas.double_click(bpy.context, g, x + w / 2, y + 4), "open")
        self.assertEqual(gt.scope_of(self.head), compound)
        tree = gt.tree_of(self.head)
        inside = {n.gl_name for n in tree.nodes if gt.ours(n)}
        self.assertTrue(set(names) <= inside, inside)
        self.assertIn("Input", {n.gl_type for n in tree.nodes if gt.ours(n)})
        self.assertIn(compound, {n["name"] for n in helper_graph(self.head)["nodes"]})  # (the groom's own: whole)
        # A param set inside: the whole graph's compound holds it.
        inner = gt.node_named(tree, names[0])
        spec = next(s for s in gt.node_param_specs(inner) if s.get("kind") == "float")
        before = self.param_scoped(compound, names[0], spec["name"])
        gt.set_param_value(self.head, inner, spec["name"], float(before) + 0.25)
        self.assertAlmostEqual(self.param_scoped(compound, names[0], spec["name"]), float(before) + 0.25, 5)
        # Promote to Compound: shown on the compound, its menu checked.
        gt.promote_param(self.head, names[0], spec["name"], True)
        tree = gt.tree_of(self.head)
        self.assertTrue(gt.promoted(tree, names[0], spec["name"]))
        gt.promote_param(self.head, names[0], spec["name"], False)
        self.assertFalse(gt.promoted(gt.tree_of(self.head), names[0], spec["name"]))
        # U: back out; the compound in the tree again.
        self.assertTrue(gt.leave_compound(self.head))
        self.assertEqual(gt.scope_of(self.head), "")
        tree = gt.tree_of(self.head)
        self.assertIn(compound, {n.gl_name for n in tree.nodes if gt.ours(n)})
        self.assertFalse(gt.leave_compound(self.head))
        importlib.import_module(bu.MODULE + ".graph").ungroup(self.head, compound)

    def param_scoped(self, compound, node, param):
        return process.call("get_param", session=groom.runtime(self.head).session, scope=compound, node=node,
                            param=param)["value"]

    def test_8g_canvas_arranged_by_hand(self):
        """PR #107's Graph Editor in Blender (graph_arrange.py, the helper's arrange.cpp): the wire
        styles are the core's (their port checked against the helper's), Align and
        Tidy lay out the cards as drawn, a teleported link is drawn out of its portal's dots, Pass
        Through as Output gives the node a port, and a folded backdrop hides its nodes."""
        import types
        canvas = importlib.import_module(bu.MODULE + ".graph_canvas")
        arrange = importlib.import_module(bu.MODULE + ".graph_arrange")
        session = groom.runtime(self.head).session
        tree = gt.rebuild(self.head)
        view2d = types.SimpleNamespace(view_to_region=lambda x, y, clip=False: (100.0 + x, 900.0 + y))
        region = types.SimpleNamespace(width=4000, height=2000, view2d=view2d)

        def graph():
            return canvas.Graph(bpy.context, region, tree)

        def laid_out_as_graph():  # every GroomLab node where the graph has it (the pins left as they are)
            t = gt.tree_of(self.head)
            for gnode in helper_graph(self.head)["nodes"]:
                node = gt.node_named(t, gnode["name"])
                self.assertIsNotNone(node, gnode["name"])
                x, y = gt.get_location(node)
                self.assertAlmostEqual(x, gnode["ui"]["x"], 2)
                self.assertAlmostEqual(-y, gnode["ui"]["y"], 2)

        # The port drawn every frame: the core's wireRoute, through the helper.
        for style in arrange.WIRE_STYLES:
            for a, b, below, through, gap in (((0, 0), (300, 80), None, False, None), ((300, 0), (0, 40), None, False, None),
                                              ((300, 0), (0, 40), 120.0, False, None), ((0, 0), (10, 90), None, True, None),
                                              ((0, 0), (12, 4), None, False, None), ((300, 0), (0, 200), 260.0, False, 110.0)):
                args = {"style": style, "ax": a[0], "ay": a[1], "bx": b[0], "by": b[1], "through": through}
                if below is not None:
                    args["below"] = below
                if gap is not None:
                    args["gap"] = gap
                want = [tuple(s) for s in process.call("wire_route", **args)["steps"]]
                got = arrange.wire_route(style, a[0], a[1], b[0], b[1], below, through, gap)
                self.assertEqual(len(got), len(want), style)
                for s, w in zip(got, want):
                    for u, v in zip(s, w):
                        self.assertAlmostEqual(u, v, 6)
        # The cards the core lays out are the ones drawn.
        g = graph()
        for box in g.boxes:
            w, h = arrange.card_size(box.node)
            self.assertAlmostEqual(box.rect[2], w * g.k, 3)
            self.assertAlmostEqual(box.rect[3], h * g.k, 3)
        # Align (node menu > Align): the selected cards' tops in one row.
        names = [n.gl_name for n in tree.nodes if gt.ours(n)][:2]
        gt.align(self.head, "top", arrange.card_boxes(tree, set(names)))
        tops = {n["name"]: n["ui"]["y"] for n in helper_graph(self.head)["nodes"] if n["name"] in names}
        self.assertEqual(len(set(tops.values())), 1)
        tree = gt.tree_of(self.head)
        self.assertAlmostEqual(-gt.get_location(gt.node_named(tree, names[0]))[1], tops[names[0]], 3)
        # Tidy Layout (L): every card laid out by its links.
        gt.tidy(self.head, arrange.card_boxes(tree), [])
        tree = gt.tree_of(self.head)
        laid_out_as_graph()
        # The right-click menus: a wire's (Teleport, a pin, Delete), an input's (Pass Through as Output).
        tree = gt.tree_of(self.head)
        g = graph()
        link = next(l for l in tree.links if gt.ours(l.from_node) and gt.ours(l.to_node))
        a = g.socket_point(link.from_node, link.from_socket, True)
        b = g.socket_point(link.to_node, link.to_socket, False)
        mid = canvas._wire_points(a, b, g.k)[10]
        if g.wire_at(*mid) == link and g.box_at(*mid) is None:
            self.assertEqual(canvas._menu_here(tree, g, *mid), arrange.GROOMLAB_MT_graph_canvas_link.__name__)
            self.assertEqual(arrange.target["link"]["to"], link.to_node.gl_name)
        self.assertEqual(canvas._menu_here(tree, g, *b), arrange.GROOMLAB_MT_graph_canvas_port.__name__)
        self.assertEqual(arrange.target["port"], {"node": link.to_node.gl_name, "name": link.to_socket.identifier,
                                                  "passes": ""})
        ctx = gu.MenuContext(tree=tree)
        for path, ids in (("graph/linkMenu", ["link.teleport", "link.pin", "link.delete"]),
                          ("graph/portalMenu", ["portal.rename", "portal.delete"]), ("graph/portMenu", ["port.passThrough"]),
                          ("graph/alignMenu", ["align.row", "align.tidy"])):
            entries = gu.prepare(gu.resolve((gu.get(path) or {}).get("items") if isinstance(gu.get(path), dict)
                                            else gu.get(path)), ctx, path)
            shown = [e[6] for e in entries if e[0] == "op"]
            for i in ids:
                self.assertIn(i, shown, path)
        # A Shift+drag carries what feeds the node; Ctrl+drag what it feeds.
        canvas._press.clear()
        canvas._press.update(node=link.to_node, shift=True, ctrl=False, alt=False, nodes=None, dots=[])
        canvas._begin_move(bpy.context, tree)
        self.assertIn(link.from_node, canvas._press["nodes"])
        canvas._press.update(node=link.from_node, shift=False, ctrl=True, nodes=None, dots=[])
        canvas._begin_move(bpy.context, tree)
        self.assertIn(link.to_node, canvas._press["nodes"])
        canvas._press.clear()
        # Teleport a link: drawn out of its portal's dots, not as a wire; the link stays.
        link = next(l for l in tree.links if gt.ours(l.from_node) and gt.ours(l.to_node))
        to, into = link.to_node.gl_name, link.to_socket.identifier
        portal, exit_index = gt.teleport_link(self.head, to, into, (0.0, 0.0), (50.0, 0.0))
        tree = gt.tree_of(self.head)
        self.assertEqual([p["name"] for p in gt.portals_of(tree)], [portal])
        g = graph()
        self.assertEqual(len(g.dots), 2)
        link = next(l for l in tree.links if gt.ours(l.to_node) and l.to_node.gl_name == to and l.to_socket.identifier == into)
        self.assertFalse(g.drawn_as_wire(link))
        dot = next(d for d, _at in g.dots if d.exit == exit_index)
        self.assertEqual(g.dot_at(*g.dot_point(dot))[0].portal, portal)
        gt.remove_portal(self.head, portal)
        tree = gt.tree_of(self.head)
        self.assertEqual(gt.portals_of(tree), [])
        laid_out_as_graph()
        # Pass Through as Output: a thru_ port of the node's own, its links kept through a rebuild.
        node = next(n for n in tree.nodes if gt.ours(n) and len(n.inputs) and n.inputs[0].identifier == "strands")
        name = node.gl_name
        self.assertTrue(gt.set_pass_through(self.head, name, "strands", True))
        tree = gt.tree_of(self.head)
        self.assertIn("thru_strands", [s.identifier for s in gt.node_named(tree, name).outputs])
        self.assertEqual(gt.pass_through(tree, name), ["strands"])
        gt.set_pass_through_name(self.head, name, "strands", "Raw")
        tree = gt.tree_of(self.head)
        self.assertIn("Raw", [s.name for s in gt.node_named(tree, name).outputs])
        gt.set_pass_through(self.head, name, "strands", False)
        tree = gt.tree_of(self.head)
        self.assertNotIn("thru_strands", [s.identifier for s in gt.node_named(tree, name).outputs])
        # A backdrop folded: kept in the graph with its description; its nodes hidden, drawn as a strip.
        authoring = importlib.import_module(bu.MODULE + ".graph_authoring")
        frame = authoring.add_backdrop(self.head, [name], "Look")
        with gt.building():
            frame["gl_description"] = "the hair's look"
            frame["gl_collapsed"] = True
        gt.push_positions(self.head, tree)
        b = next(b for b in helper_graph(self.head)["backdrops"] if b["title"] == "Look")
        self.assertEqual((b.get("description"), b.get("collapsed")), ("the hair's look", True))
        g = graph()
        self.assertNotIn(name, g.by_name)
        self.assertIn(name, g.hidden)
        r = dict(g.frames)[frame]
        self.assertAlmostEqual(r[3], (arrange.backdrop_header(b) + 16.0) * g.k, 3)
        tree = gt.rebuild(self.head)
        frame = next(f for f in gt.frames(tree) if f.label == "Look")
        self.assertTrue(frame.get("gl_collapsed"))
        with gt.building():
            tree.nodes.remove(frame)
        gt.push_positions(self.head, tree)
        self.assertNotIn("Look", [b["title"] for b in helper_graph(self.head).get("backdrops") or []])
        # Duplicate (Ctrl+D): a copy reading what its node reads.
        made = gt.duplicate_nodes(self.head, [name])
        data = helper_graph(self.head)
        feeds = {(c["from"], c["input"]) for c in data["connections"] if c["to"] == name}
        self.assertEqual({(c["from"], c["input"]) for c in data["connections"] if c["to"] == made[0]}, feeds)
        self.assertIsNotNone(gt.node_named(gt.tree_of(self.head), made[0]))
        process.call("edit_graph", session=session, op="remove_node", name=made[0])
        importlib.import_module(bu.MODULE + ".graph").refresh(self.head)
        self.assertIsNone(gt.node_named(gt.tree_of(self.head), made[0]))

    def test_8b_preset_makes_the_maps_it_reads(self):
        # A preset reading a painted map the groom lacks (flow_with_guides' guideAreas): the map is
        # made (black, a vertex map), so the groom evaluates at once; applied again, it is kept.
        head = self.head
        self.assertNotIn("guideAreas", {m["name"] for m in ge.painted_maps(head)})
        self.assertEqual(bpy.ops.groomlab.graph_preset(name="flow_with_guides", mode="APPLY"), {"FINISHED"})
        self.assertIn(("guideAreas", "vertices"), {(m["name"], m["kind"]) for m in ge.painted_maps(head)})
        settle(head)
        self.assertEqual(groom.runtime(head).errors, [])
        self.assertEqual(bpy.ops.groomlab.graph_preset(name="flow_with_guides", mode="APPLY"), {"FINISHED"})
        self.assertEqual([m["name"] for m in ge.painted_maps(head)].count("guideAreas"), 1)
        tree = self.tree()
        self.assertIn("blend", {n.gl_name for n in tree.nodes if gt.ours(n)})

    def test_9_remove_groom(self):
        self.assertEqual(bpy.ops.groomlab.remove_groom(), {"FINISHED"})
        self.assertIsNone(gt.tree_of(self.head))
        self.assertFalse([t for t in bpy.data.node_groups if t.bl_idname == gt.TREE])


if __name__ == "__main__":
    bu.run(GraphEditorTest)
