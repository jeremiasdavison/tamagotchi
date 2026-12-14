import { test } from "node:test";
import assert from "node:assert/strict";
import { agregarASeccion, buscar, ejecutarHerramienta, guardar, rutaSegura, type Exec } from "../src/vault.ts";

const b64 = (t: string) => Buffer.from(t, "utf8").toString("base64");
// vault falso: path -> texto; "dir" -> lista
function fake(files: Record<string, string>, dirs: Record<string, string[]> = {}) {
  const writes: { path: string; content: string; sha?: string; message: string }[] = [];
  const exec: Exec = async (slug, a) => {
    if (slug === "GITHUB_GET_REPOSITORY_CONTENT") {
      const p = String(a.path);
      if (p in files) return { successful: true, data: { content: { content: b64(files[p]), encoding: "base64", sha: "sha-" + p } } };
      if (p in dirs) return { successful: true, data: { content: dirs[p].map((n) => ({ name: n, type: n.endsWith(".md") ? "file" : "dir" })) } };
      return { successful: false, error: "404 Not Found" };
    }
    if (slug === "GITHUB_CREATE_OR_UPDATE_FILE_CONTENTS") { writes.push({ path: String(a.path), content: String(a.content), sha: a.sha as string | undefined, message: String(a.message) }); return { successful: true, data: {} }; }
    if (slug === "GITHUB_SEARCH_CODE") return { successful: true, data: { items: [{ path: "Wiki/A.md" }, { path: "Proyectos/B.md" }] } };
    return { successful: false, error: "?" };
  };
  return { exec, writes };
}
const AHORA = new Date("2026-12-14T15:30:00Z"); // 12:30 en Buenos Aires

test("rutaSegura rechaza lo que el vault no permite", () => {
  for (const mala of ["a.txt", "../x.md", ".obsidian/x.md", "CLAUDE.md", "Wiki/AGENTS.md", "a//b.md"]) assert.throws(() => rutaSegura(mala), undefined, mala);
  assert.equal(rutaSegura("/Proyectos/Mi idea.md"), "Proyectos/Mi idea.md");
});

test("daily nuevo: crea el archivo con ## Notas", async () => {
  const f = fake({});
  await guardar(f.exec, "hoy", "Llamar al contador", "agregar", AHORA);
  assert.equal(f.writes[0].path, "Áreas/Daily Report/2026-12-14.md");
  assert.equal(f.writes[0].content, "# Daily Report - 2026-12-14\n\n## Notas\n- Llamar al contador\n");
  assert.equal(f.writes[0].sha, undefined);
});

test("daily existente: agrega bajo ## Notas y usa el sha", async () => {
  const f = fake({ "Áreas/Daily Report/2026-12-14.md": "# Daily Report - 2026-12-14\n\n## Notas\n- uno\n\n## Decisiones\n- d\n" });
  await guardar(f.exec, "", "dos", "agregar", AHORA);
  assert.equal(f.writes[0].content, "# Daily Report - 2026-12-14\n\n## Notas\n- uno\n- dos\n\n## Decisiones\n- d\n");
  assert.equal(f.writes[0].sha, "sha-Áreas/Daily Report/2026-12-14.md");
  assert.match(f.writes[0].message, /^AI Square: Áreas\/Daily Report\/2026-12-14\.md/);
});

test("nota nueva lleva frontmatter; carpeta inexistente se rechaza; acentos intactos", async () => {
  const f = fake({}, { Proyectos: ["Otra.md"] });
  await guardar(f.exec, "Proyectos/Idea.md", "Ñandú: revisión", "nueva", AHORA);
  assert.match(f.writes[0].content, /^---\ntags: \[ai-square\]\nfecha_creacion: 2026-12-14\nultima_revision: 2026-12-14\n---\n# Idea\n\nÑandú: revisión\n$/);
  await assert.rejects(guardar(f.exec, "Nueva/Idea.md", "x", "agregar", AHORA), /no creo carpetas/);
  assert.equal(f.writes.length, 1);
});

test("nota existente: agrega al final, toca ultima_revision y no pisa", async () => {
  const f = fake({ "Wiki/A.md": "---\nultima_revision: 2026-01-01\n---\n# A\n\ntexto\n" });
  await assert.rejects(guardar(f.exec, "Wiki/A.md", "x", "nueva", AHORA), /ya existe/);
  await guardar(f.exec, "Wiki/A.md", "más", "agregar", AHORA);
  assert.equal(f.writes[0].content, "---\nultima_revision: 2026-12-14\n---\n# A\n\ntexto\n\nmás\n");
});

test("buscar y herramienta con error devuelve el mensaje, no lanza", async () => {
  const f = fake({});
  assert.match(await buscar(f.exec, "contador"), /Wiki\/A\.md, Proyectos\/B\.md/);
  assert.match(await ejecutarHerramienta(f.exec, "guardar_en_vault", { texto: "x", ruta: "CLAUDE.md" }, AHORA), /protegida/);
  assert.equal(f.writes.length, 0);
});

test("agregarASeccion crea la sección si falta", () => {
  assert.equal(agregarASeccion("# T\n", "Notas", "- a"), "# T\n\n## Notas\n- a\n");
});
