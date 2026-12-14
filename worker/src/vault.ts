// Vault de Obsidian en GitHub (jeremiasdavison/jeremiasdavison-vault), leído y escrito por la API de GitHub vía Composio.
// Reglas del propio vault (CLAUDE.md): solo notas .md, sin carpetas nuevas, sin tocar CLAUDE.md / AGENTS.md, nunca borrar ni pisar,
// frontmatter con tags / fecha_creacion / ultima_revision, y el Daily Report en `Áreas/Daily Report/AAAA-MM-DD.md` bajo `## Notas`.
export const REPO = { owner: "jeremiasdavison", repo: "jeremiasdavison-vault", branch: "main" };
export const DAILY_DIR = "Áreas/Daily Report";
const PROTEGIDOS = new Set(["CLAUDE.md", "AGENTS.md"]);
export const MAX_CHARS = 4000;

/** Ejecuta una herramienta de Composio y devuelve { successful, data, error }. */
export type Exec = (slug: string, args: Record<string, unknown>) => Promise<any>;

export class VaultError extends Error {}

export function rutaSegura(ruta: string): string {
  const r = (ruta || "").trim().replace(/\\/g, "/").replace(/^\/+|\/+$/g, "");
  if (!r.toLowerCase().endsWith(".md")) throw new VaultError("La ruta tiene que terminar en .md");
  const partes = r.split("/");
  if (partes.some((p) => p === "" || p === "." || p === ".." || p.startsWith("."))) throw new VaultError("Ruta no válida.");
  if (PROTEGIDOS.has(partes[partes.length - 1])) throw new VaultError("Esa nota está protegida.");
  partes[partes.length - 1] = partes[partes.length - 1].replace(/[\\:*?"<>|]/g, "").trim();
  if (!partes[partes.length - 1] || partes[partes.length - 1] === ".md") throw new VaultError("Nombre de nota no válido.");
  return partes.join("/");
}

export function agregarASeccion(texto: string, seccion: string, bullet: string): string {
  const lineas = texto.split("\n");
  const ini = lineas.findIndex((l) => l.trim() === `## ${seccion}`);
  if (ini < 0) return `${texto.replace(/\n+$/, "")}\n\n## ${seccion}\n${bullet}\n`;
  let fin = lineas.findIndex((l, i) => i > ini && l.startsWith("## "));
  const hayMas = fin >= 0;
  if (!hayMas) fin = lineas.length;
  let pos = fin;
  while (pos > ini + 1 && lineas[pos - 1].trim() === "") pos--;
  lineas.splice(pos, 0, bullet);
  const out = lineas.join("\n");
  return hayMas ? out : out.replace(/\n+$/, "") + "\n";
}

export function tocarRevision(texto: string, fecha: string): string {
  return texto.replace(/^(ultima_revision:\s*).*$/m, (_m, a) => a + fecha);
}

export function fechaBA(ahora: Date): { fecha: string; hora: string } {
  const f = new Intl.DateTimeFormat("en-CA", { timeZone: "America/Argentina/Buenos_Aires", year: "numeric", month: "2-digit", day: "2-digit" }).format(ahora);
  const h = new Intl.DateTimeFormat("en-GB", { timeZone: "America/Argentina/Buenos_Aires", hour: "2-digit", minute: "2-digit" }).format(ahora);
  return { fecha: f, hora: h };
}

function b64ToUtf8(b64: string): string {
  const bin = atob(b64.replace(/\s+/g, ""));
  return new TextDecoder().decode(Uint8Array.from(bin, (c) => c.charCodeAt(0)));
}

export type Leido = { tipo: "archivo"; texto: string; sha: string } | { tipo: "carpeta"; nombres: string[] } | null;

export async function leer(exec: Exec, path: string): Promise<Leido> {
  const r = await exec("GITHUB_GET_REPOSITORY_CONTENT", { ...REPO, ref: REPO.branch, path });
  if (!r || r.successful === false) {
    if (/404|not found/i.test(String(r?.error || ""))) return null;
    throw new VaultError("No pude leer el vault: " + String(r?.error || "error").slice(0, 120));
  }
  const c = r.data?.content ?? r.data;
  if (Array.isArray(c)) return { tipo: "carpeta", nombres: c.map((x: { name: string; type: string }) => (x.type === "dir" ? x.name + "/" : x.name)) };
  if (c && typeof c.content === "string") {
    const texto = c.encoding === "base64" || !c.encoding ? b64ToUtf8(c.content) : c.content;
    return { tipo: "archivo", texto, sha: String(c.sha || "") };
  }
  return null;
}

export async function leerNota(exec: Exec, ruta: string): Promise<string> {
  const p = (ruta || "").trim().replace(/^\/+|\/+$/g, "");
  if (p.split("/").some((s) => s === ".." || s.startsWith("."))) throw new VaultError("Ruta no válida.");
  const l = await leer(exec, p);
  if (!l) return "No existe esa ruta en el vault.";
  if (l.tipo === "carpeta") return "Carpeta con: " + l.nombres.slice(0, 60).join(", ");
  return l.texto.length > 6000 ? l.texto.slice(0, 6000) + "\n[...recortado]" : l.texto;
}

export async function buscar(exec: Exec, texto: string): Promise<string> {
  const q = `${String(texto).replace(/["\n]/g, " ").trim().slice(0, 80)} repo:${REPO.owner}/${REPO.repo}`;
  const r = await exec("GITHUB_SEARCH_CODE", { q, per_page: 8 });
  if (!r || r.successful === false) throw new VaultError("No pude buscar en el vault: " + String(r?.error || "error").slice(0, 120));
  const items = (r.data?.items ?? r.data?.details?.items ?? []) as { path?: string }[];
  return items.length ? "Notas que lo mencionan: " + items.map((i) => i.path).join(", ") : "No encontré notas con eso.";
}

export async function guardar(exec: Exec, ruta: string, texto: string, modo: string, ahora = new Date()): Promise<string> {
  const { fecha, hora } = fechaBA(ahora);
  const t = (texto || "").replace(/\r\n?/g, "\n").trim();
  if (!t) throw new VaultError("No hay nada para guardar.");
  if (t.length > MAX_CHARS) throw new VaultError(`El texto es demasiado largo (máximo ${MAX_CHARS} caracteres).`);
  if (modo !== "agregar" && modo !== "nueva") throw new VaultError('El modo es "agregar" o "nueva".');
  const diario = ["", "hoy", "daily", "daily report"].includes((ruta || "").trim().toLowerCase());
  const path = diario ? `${DAILY_DIR}/${fecha}.md` : rutaSegura(ruta);
  if (diario) rutaSegura(path);
  const actual = await leer(exec, path);
  if (actual && actual.tipo === "carpeta") throw new VaultError("Esa ruta es una carpeta.");
  if (modo === "nueva" && actual) throw new VaultError("Esa nota ya existe; usá modo agregar.");
  if (!actual && !diario) {
    const dir = path.split("/").slice(0, -1).join("/");
    if (dir) {
      const d = await leer(exec, dir);
      if (!d || d.tipo !== "carpeta") throw new VaultError("Esa carpeta no existe; no creo carpetas nuevas.");
    }
  }
  const base = actual && actual.tipo === "archivo" ? actual : null;
  let nuevo: string;
  if (diario) {
    const bullet = "- " + t.split(/\s+/).join(" ");
    nuevo = agregarASeccion(base ? base.texto : `# Daily Report - ${fecha}\n\n## Notas\n`, "Notas", bullet);
  } else if (base) {
    nuevo = tocarRevision(base.texto.replace(/\n+$/, ""), fecha) + "\n\n" + t + "\n";
  } else {
    const titulo = path.split("/").pop()!.replace(/\.md$/i, "");
    nuevo = `---\ntags: [ai-square]\nfecha_creacion: ${fecha}\nultima_revision: ${fecha}\n---\n# ${titulo}\n\n${t}\n`;
  }
  const resumen = t.replace(/\s+/g, " ").slice(0, 60);
  const r = await exec("GITHUB_CREATE_OR_UPDATE_FILE_CONTENTS", {
    ...REPO, path, content: nuevo, message: `AI Square: ${path} (${resumen})`, ...(base?.sha ? { sha: base.sha } : {}),
  });
  if (!r || r.successful === false) throw new VaultError("GitHub no aceptó el cambio: " + String(r?.error || "error").slice(0, 120));
  void hora;
  return `Guardado en ${path} y subido a GitHub.`;
}

/** Herramientas en formato de funciones de OpenAI / xAI. */
export const VAULT_TOOLS = [
  { type: "function", function: { name: "guardar_en_vault", description: "Guarda una nota en el vault de Jeremías (GitHub). Sin ruta o con 'hoy' agrega una viñeta al Daily Report de hoy. Con ruta (.md en una carpeta existente) agrega o crea esa nota. No borra nada.",
    parameters: { type: "object", properties: { texto: { type: "string" }, ruta: { type: "string", description: "'hoy' o ruta como 'Proyectos/Idea.md'" }, modo: { type: "string", enum: ["agregar", "nueva"] } }, required: ["texto"] } } },
  { type: "function", function: { name: "leer_vault", description: "Lee una nota del vault o lista una carpeta. Ruta vacía = raíz.",
    parameters: { type: "object", properties: { ruta: { type: "string" } }, required: ["ruta"] } } },
  { type: "function", function: { name: "buscar_en_vault", description: "Busca un texto en las notas del vault y devuelve las rutas.",
    parameters: { type: "object", properties: { texto: { type: "string" } }, required: ["texto"] } } },
];

export async function ejecutarHerramienta(exec: Exec, name: string, args: Record<string, unknown>, ahora = new Date()): Promise<string> {
  try {
    if (name === "guardar_en_vault") return await guardar(exec, String(args.ruta ?? "hoy"), String(args.texto ?? ""), String(args.modo ?? "agregar"), ahora);
    if (name === "leer_vault") return await leerNota(exec, String(args.ruta ?? ""));
    if (name === "buscar_en_vault") return await buscar(exec, String(args.texto ?? ""));
    return "Herramienta desconocida.";
  } catch (e) {
    return e instanceof Error ? e.message : "Error.";
  }
}
