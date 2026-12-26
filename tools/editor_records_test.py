"""Check anonymous record shapes in the native server, including incomplete edits."""
import os
from pathlib import Path
import queue
from tempfile import TemporaryDirectory
import time

from syntax_plugins_test import Editor, LSP, items


MAIN = r'''import { store } from "std/reactivity";
import { editorValues, editors, fillEditors, resetEditors } from "std/ui/forms";
import { projectWithDefaults } from "std/schema";
import { parse } from "std/json";

enum Mode { Idle, Ready }
struct Page {
    mode: Mode = .Idle;
    titles: string[] = [];
    summary: string = "";
}
@derive(Schema) struct Summary {
    active: bool;
    @maxCodeUnits(255) name: string = "";
}
struct View { saved: Summary | null; }
fn show(view: &View) {
    const card = view.saved ?? return;
    page.patch({ summary: card.name });
}
const page = store<Page>({});
const inputs = editors({ email: "", password: "" });
fn main() {
    const data = parse("{\"active\":true}") else panic("data");
    const summary = projectWithDefaults<Summary>(&data) else return;
    fillEditors(inputs, { email: summary.name });
    const form = editorValues(inputs);
    page.patch({ titles: [], mode: .Ready, summary: form.email });
    page.mutate(state => { state.summary = inputs.email.value.text(); });
    resetEditors(inputs);
    page.reset();
}
'''
FORMS = '''import { textForm as text } from "std/ui/forms";
import { form, group, shapeField } from "std/forms";
import { store } from "std/reactivity";

const login = text({ email: "", password: "" });
const profile = form({ name: "guest", age: 0 });
const labels = shapeField<string>();
const translations = form({ title: "", labels });
const layout = form({ position: (12, 14), labels: [("caption", 1)] });
const person = group({ city: "", country: "" });
const page = store({ name: "", busy: false });
fn main() {
    login.setValues({ email: "Ada" });
    login.setErrors({ email: "taken" });
    page.value.busy = true;
    page.value.name = profile.values.name;
    const number = profile.fields.age.value;
    translations.values.title = "Hello";
    const _ = labels.fill(labels.value);
    const currentLabels = translations.values.labels;
    const labelField = translations.fields.labels;
    layout.values.position[1] += 2;
    const firstLabel = layout.values.labels[0][0];
    const city = person.value.city;
    const current = login.values.email;
    const raw = login.fields.password.value.text();
    const messages = login.errors.email;
}
'''
IMPORTED_FORM = '''import { addressForm as signup } from "./model";
fn main() {
    const value = signup.values.address;
}
'''
IMPORTED_SCHEMA = '''import { account as page } from "./model";
import { TextInput } from "std/ui";
fn main() {
    const age = page.values.age;
    const view = <TextInput field={page.fields.user} label="User" />;
}
'''
SHADOW_FORM = '''struct Local { values: string; }
fn textForm<T>(data: T): Local => { values: "" };
fn main() {
    const local = textForm({ hidden: "" });
    const length = local.values.length;
}
'''
MODEL = '''import { editors as fields, textForm } from "std/ui/forms";
import { field, form as make } from "std/forms";
const user = field("");
const initial = { user, age: 0 };
export const account = make(initial);
export const contact = fields({ address: "", country: "" });
export const addressForm = textForm({ address: "", country: "" });
'''
IMPORT = '''import { contact as data } from "./model";
fn main() {
    const name = data.address.value.text();
}
'''
PLAIN = '''fn main() {
    const options = { count: 2, text: "" };
    const value = options.count;
}
'''
SHADOW = '''fn editors<T>(input: &T): string => "";
fn main() {
    const local = editors({ secret: "" });
    const count = local.length;
}
'''


def diagnostics(editor, version):
    deadline = time.monotonic() + 45
    while True:
        for message in editor.notifications:
            if message.get("method") != "textDocument/publishDiagnostics":
                continue
            params = message["params"]
            if params["uri"] == (editor.root / "main.te").as_uri() and params.get("version", version) == version:
                return params["diagnostics"]
        try:
            item = editor.messages.get(timeout=max(0, deadline - time.monotonic()))
        except queue.Empty as exc:
            raise AssertionError(f"no diagnostics for version {version}") from exc
        assert item is not None, editor.process.poll()
        editor.notifications.append(item)


def check(root, source, edits):
    (root / "main.te").write_text(source)
    editor = Editor(LSP, root, dict(os.environ, HOME=str(root), CFFIXED_USER_HOME=str(root)))
    try:
        editor.open("main.te", source)
        errors = diagnostics(editor, 1)
        assert not errors, errors
        if source == MAIN:
            for marker, detail in [
                ("const inpu", "inputs: { email: Store<TextEditor>, password: Store<TextEditor> }"),
                ("const for", "form: { email: string, password: string }"),
                ("const car", "card: Summary"),
                ("form.em", "string"),
                ("inputs.em", "Store<TextEditor>"),
            ]:
                value = editor.query("main.te", "hover", source, marker)["contents"]["value"]
                assert detail in value and "@object:" not in value, value
            for marker, path in [("inputs = edi", "std/ui/forms.te"), ("page.pat", "std/reactivity.te")]:
                target = editor.query("main.te", "definition", source, marker)
                assert target["uri"].endswith(path), target

        if source == FORMS:
            for marker, expected_type in [
                ("login.values.em", "string"), ("login.fields.pa", "Store<TextEditor>"),
                ("login.errors.em", "string[]"), ("profile.values.na", "string"),
                ("profile.fields.ag", "Field"), ("person.value.ci", "string"),
                ("labels.val", "Map<string, string>"),
                ("translations.values.lab", "Map<string, string>"),
                ("translations.fields.lab", "ShapeField<string>"),
                ("layout.values.pos", "[int, int]"),
                ("layout.values.lab", "[string, int][]"),
            ]:
                hover = editor.query("main.te", "hover", source, marker)
                assert expected_type in hover["contents"]["value"], (marker, hover)
            for marker in ("login.setV", "login.setE"):
                target = editor.query("main.te", "definition", source, marker)
                assert target["uri"].endswith("std/ui/forms.te"), target

            for marker, declaration, key in [
                ("profile.values.na", "const profile =", "name"),
                ("profile.fields.ag", "const profile =", "age"),
                ("person.value.ci", "const person =", "city"),
                ("login.fields.pa", "const login =", "password"),
            ]:
                target = editor.query("main.te", "definition", source, marker)
                lines = source.splitlines()
                line = next(n for n, text in enumerate(lines) if text.startswith(declaration))
                start = lines[line].index(key + ":")
                assert target and target["uri"].endswith("/main.te"), (marker, target)
                assert target["range"] == {
                    "start": {"line": line, "character": start},
                    "end": {"line": line, "character": start + len(key)},
                }, (marker, target)

        if source == IMPORTED_SCHEMA:
            lines = MODEL.splitlines()
            line = next(n for n, text in enumerate(lines) if text.startswith("const initial ="))
            for marker, key, detail in [("page.values.ag", "age", "int"), ("page.fields.us", "user", "Field<string>")]:
                hover = editor.query("main.te", "hover", source, marker)
                assert detail in hover["contents"]["value"], (marker, hover)
                target = editor.query("main.te", "definition", source, marker)
                assert target and target["uri"] == (root / "model.te").as_uri(), (marker, target)
                start = lines[line].index(key)
                assert target["range"] == {
                    "start": {"line": line, "character": start},
                    "end": {"line": line, "character": start + len(key)},
                }, (marker, target)

        for version, (old, new, marker, expected, excluded) in enumerate(edits, 2):
            text = source.replace(old, new)
            editor.notifications.clear()
            editor.edit("main.te", text, version)
            # Suggestions must work both while a check is queued and after recovery.
            for stage in ("typing", "checked"):
                if stage == "checked":
                    errors = diagnostics(editor, version)
                    if "unknownName" in text:
                        assert any("unknown patch field 'unknownName'" in e["message"] for e in errors), errors
                    elif "emali" in text:
                        problem = next(e for e in errors if "unknown form field 'emali'" in e["message"])
                        location = problem["range"]["start"]
                        assert text.splitlines()[location["line"]][location["character"]:].startswith("emali")
                    elif source == text or new == "address":
                        assert not errors, errors
                result = editor.query("main.te", "completion", text, marker)
                fields = {item["label"] for item in items(result) or []}
                assert expected <= fields and not fields.intersection(excluded), (stage, marker, fields)
    finally:
        editor.close()


def main():
    keys = {"email", "password"}
    with TemporaryDirectory() as directory:
        root = Path(directory).resolve()
        (root / "model.te").write_text(MODEL)
        check(root, MAIN, [
            ("inputs.email.value.text()", "inputs.", "inputs.", keys, set()),
            ("inputs.email.value.text()", "inputs.em", "inputs.em", keys, set()),
            ("form.email", "form.", "form.", keys, set()),
            ("form.email", "form.em", "form.em", keys, set()),
            ("email", "address", "inputs.add", {"address", "password"}, {"email"}),
            ("titles: []", "unknownName: []", "inputs.em", keys, {"address"}),
            ("", "", "inputs.em", keys, {"address"}),
            ("", "", "card.na", {"name", "active"}, {"??", "else"}),
            ("", "", "page.pa", {"patch", "reset", "mutate", "tryPatch"}, set()),
        ])
        check(root, FORMS, [
            ("login.values.email", "login.values.", "login.values.", keys, {"name"}),
            ("login.fields.password.value.text()", "login.fields.pa", "login.fields.pa", keys, set()),
            ("login.errors.email", "login.errors.", "login.errors.", keys, set()),
            ("translations.values.labels", "translations.values.", "translations.values.", {"title", "labels"}, {"age"}),
            ("translations.fields.labels", "translations.fields.", "translations.fields.", {"title", "labels"}, {"age"}),
            ("profile.values.name", "profile.values.", "profile.values.", {"name", "age"}, keys),
            ("profile.fields.age.value", "profile.fields.", "profile.fields.", {"name", "age"}, keys),
            ("person.value.city", "person.value.", "person.value.", {"city", "country"}, keys),
            ("page.value.busy", "page.value.bu", "page.value.bu", {"name", "busy"}, keys),
            ("setValues({ email", "setValues({ emali", "login.setV", {"setValues", "setErrors"}, set()),
            ("setErrors({ email", "setErrors({ emali", "login.setE", {"setValues", "setErrors"}, set()),
            ("", "", "login.", {"setValues", "setErrors", "values", "fields", "errors", "reset"}, keys),
        ])
        check(root, IMPORTED_FORM, [
            ("signup.values.address", "signup.values.", "signup.values.", {"address", "country"}, {"email"}),
        ])
        check(root, IMPORTED_SCHEMA, [
            ("page.values.age", "page.values.", "page.values.", {"age", "user"}, keys),
            ("page.fields.user", "page.fields.", "page.fields.", {"age", "user"}, keys),
        ])
        check(root, SHADOW_FORM, [
            ("local.values.length", "local.values.", "local.values.", set(), {"hidden"}),
        ])
        check(root, IMPORT, [
            ("data.address.value.text()", "data.", "data.", {"address", "country"}, {"email"}),
        ])
        check(root, PLAIN, [
            ("options.count", "options.", "options.", {"count", "text"}, {"email"}),
        ])
        check(root, SHADOW, [
            ("local.length", "local.", "local.", set(), {"secret"}),
        ])
    print("Editor record shapes and recovery OK")


if __name__ == "__main__":
    main()
