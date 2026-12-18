# DrawCAD – návrh architektúry

Stav: **návrh na schválenie** (bez kódu). Otázky z kap. 17 zodpovedané 13. 12. 2026. Dátum: 13. 12. 2026.
Overené voči dokumentácii Claude Code CLI (code.claude.com/docs, december 2026) a build123d 0.14.0.

Obsah:

1. [Zhrnutie rozhodnutí](#1-zhrnutie-rozhodnutí)
2. [Voľba technológie](#2-voľba-technológie)
3. [Architektúra a moduly](#3-architektúra-a-moduly)
4. [Priebeh práce (stavový automat)](#4-priebeh-práce-stavový-automat)
5. [Volanie Claude Code (agent_runner)](#5-volanie-claude-code-agent_runner)
6. [Nástroje pre Claude (MCP server drawcad)](#6-nástroje-pre-claude-mcp-server-drawcad)
6a. [Znalosti pre Claude: skills a normy v kóde](#6a-znalosti-pre-claude-skills-a-normy-v-kóde)
7. [Formát analysis.json](#7-formát-analysisjson)
8. [Kontrakt model.py](#8-kontrakt-modelpy)
9. [Overenie modelu](#9-overenie-modelu)
10. [3D prehliadač](#10-3d-prehliadač)
11. [Export](#11-export)
12. [Projekt na disku a verzie](#12-projekt-na-disku-a-verzie)
13. [Štruktúra repozitára](#13-štruktúra-repozitára)
14. [Inštalátor](#14-inštalátor)
15. [Fázy vývoja](#15-fázy-vývoja)
16. [Riziká](#16-riziká)
17. [Otvorené otázky](#17-otvorené-otázky)

---

## 1. Zhrnutie rozhodnutí

| Téma | Rozhodnutie |
|---|---|
| Jazyk a UI | Python 3.12 + PySide6 (Qt 6, LGPL) |
| 3D prehliadač | VTK cez `QVTKRenderWindowInteractor` |
| CAD jadro | build123d 0.14 (OpenCascade cez OCP), jednotky vždy mm |
| Beh modelu | samostatný proces `python -I -m drawcad.cad.worker` s časovým limitom, ukončenie celého stromu procesov cez Windows Job Object |
| AI | lokálny `claude -p`, výstup `stream-json`, prihlásenie predplatným, **bez API kľúča** |
| Nástroje pre Claude | vlastný MCP server `drawcad` (stdio, Python) + vstavaný nástroj `Read`; žiadny shell, žiadny web |
| Zápis súborov Claudom | iba cez MCP nástroje (`write_analysis`, `write_model`, `edit_model`): validácia a verzia pri každom zápise |
| Overenie | deterministický overovač v appke (nie Claude) porovná zmerané BRep teleso s tabuľkou rozmerov, limit 0,01 mm |
| Inštalátor | vlastný Python runtime + balíčky v jednom priečinku, Inno Setup → jeden `DrawCAD-Setup.exe` |

## 2. Voľba technológie

Zvažoval som tri varianty:

| | A: Python + PySide6 + VTK | B: Tauri/Electron + three.js + Python sidecar | C: C++ Qt + OCCT |
|---|---|---|---|
| Spolupráca s build123d | priama, ten istý jazyk a runtime | cez IPC, dva runtimy | cez vložený Python |
| 3D rez, meranie | VTK má orezové roviny, pickery a widgety hotové | treba dopísať v three.js | OCCT AIS má všetko |
| Render pohľadov na overenie | ten istý VTK offscreen | druhá renderovacia cesta v Pythone | AIS offscreen |
| Inštalátor | jeden runtime | Node/Rust + Python | C++ + Python |
| Upraviteľnosť inými | jeden jazyk | dva jazyky a IPC protokol | dva jazyky, ťažký build |

**Voľba: A.** Dôvody:

- Celá appka beží na jednom Python runtime, ktorý aj tak musíme dodať kvôli build123d. Worker, MCP server pre Claude a UI zdieľajú ten istý kód (napr. meranie, tesseláciu, overovanie), takže nevznikajú dve implementácie toho istého.
- VTK je samostatná závislosť (build123d 0.14 už používa `cadquery-ocp-novtk`, takže VTK nie je v OCP pribalené). Rez (`vtkPlane` + clipping), výber bodov (`vtkCellPicker`) a offscreen render na PNG sú v ňom hotové.
- Render 4 pohľadov pre vizuálne porovnanie s výkresom ide rovnakým VTK kódom ako prehliadač, takže Claude vidí to isté čo používateľ.
- PySide6 je LGPL, pri dynamickom linkovaní vhodné aj na distribúciu.
- Nevýhoda: UI v Qt Widgets nie je také „webovo“ moderné ako React. Pre nástroj tohto typu (tabuľky, log, 3D okno, formuláre) to nevadí a štýlovanie cez QSS stačí.

## 3. Architektúra a moduly

```
┌──────────────────────────── proces UI (PySide6) ────────────────────────────┐
│  ui/  obrazovky a widgety (bez logiky)                                       │
│    │ signály                                                                 │
│  core/  Workflow (stavový automat), Project, Versions, AnalysisModel         │
│    │                 │                     │                     │           │
│  agent_runner/     cad/runner            viewer/              export/        │
│  (claude -p)       (spúšťa worker)       (VTK)                (cez worker)   │
└────┼─────────────────┼───────────────────────────────────────────────────────┘
     │ stdin/stdout     │ subprocess + timeout
     ▼                  ▼
  claude.exe ──stdio──► MCP server drawcad ──► cad/runner ──► worker (build123d)
  (Claude Code)         (python -m drawcad.agent_tools)
```

Pravidlá závislostí (kontrolované testom importov):

- `ui` smie importovať `core`, `viewer`. Nikdy nie `agent_runner` ani `cad` priamo.
- `core` pozná iba rozhranie `AgentRunner` (abstraktná trieda), nie `claude_cli`.
- `cad` neimportuje Qt. Beží vo workeri aj v MCP serveri.
- `agent_tools` (MCP server) importuje `cad` a `core.analysis_schema`, nie `ui`.

Moduly:

| Modul | Zodpovednosť |
|---|---|
| `ui` | Okná, obrazovky (úvod, analýza, chýbajúce údaje, modelovanie, výsledok, export), tabuľka rozmerov, log krokov, chat. Jazyk UI: angličtina, všetky texty v `strings_en.py`. Žiadne emoji. |
| `core` | Stavový automat priebehu práce, projekt na disku, verzie, Pydantic model `analysis.json`, nastavenia appky. |
| `agent_runner` | Spustenie a ukončenie Claude Code, kontrola inštalácie a prihlásenia, parser `stream-json`, prompty pre jednotlivé fázy. Vymeniteľný. |
| `agent_tools` | MCP server, ktorý Claude Code spúšťa ako svoj podproces. Nástroje na zápis analýzy a modelu, build, overenie, render. |
| `cad` | Worker, spúšťanie s limitom, prepis parametrov v `model.py`, meranie, overovač, kontrola platnosti, teselácia, kontrola tlačiteľnosti. |
| `drawcad_kit` | Malá knižnica, ktorú importuje `model.py` (deklarácia kontrol a značkovanie prvkov). Samostatný balík, aby `model.py` bežal aj mimo appky len s build123d + drawcad_kit. |
| `viewer` | VTK widget: rotácia, zoom, posun, rez, meranie dvoch bodov, farebné odlíšenie odhadnutých prvkov, offscreen render. |
| `export` | STEP, STL, 3MF, OBJ, GLB; voľba jemnosti siete. Beží vo workeri. |

## 4. Priebeh práce (stavový automat)

```
NEW ─► INPUT ─► ANALYZING ─► NEEDS_INPUT ─► MODELING ─► VERIFYING ─► DONE
                    │             │  ▲          │            │          │
                    │             │  └ ESTIMATING (Claude)   │          ├─► EDITING (chat) ─► VERIFYING
                    ▼             ▼                           ▼          └─► (zmena v tabuľke: rebuild bez Claude)
                 FAILED       STOPPED                 REPAIRING (Claude, max N pokusov)
```

1. **INPUT** – výber režimu (výkres / fotka), súbory, poznámka. PDF sa v appke rasterizuje (PyMuPDF, 300 dpi) do `input/pages/page-NN.png`. Claude tak dostáva vždy PNG a nepotrebujeme poppler. Pri fotke appka vyžiada aspoň jeden známy rozmer alebo voľbu „nechať odhadnúť“.
2. **ANALYZING** – beh Claude „analysis“. Claude prečíta obrázky (`Read`) a zapíše analýzu cez `write_analysis`, ktorý ju validuje voči schéme. Beh končí, appka načíta `analysis.json`.
3. **NEEDS_INPUT** – ak `issues` obsahuje položky so `severity: "blocking"`, appka zobrazí zoznam presne v znení `message`. Pri každej: zadať hodnotu / nechať Claude odhadnúť / zastaviť. Odhady pre vybrané položky robí jeden beh „estimate“ naraz, ktorý zapíše `estimate` s hodnotou, zdôvodnením a istotou; používateľ ich potvrdí.
4. **MODELING** – beh „model“. Claude píše `model.py` po prvkoch; po každom prvku volá `build`. Každý `write_model`/`edit_model` vytvorí verziu. Živý režim je **iba vec UI**: Claude pracuje vždy rovnako, appka pri zapnutom režime po každom builde načíta náhľad a ukáže log, pri vypnutom ukazuje len priebeh.
5. **VERIFYING** – Claude musí pred koncom zavolať `verify` a mať ho zelený. Po skončení behu appka **nezávisle** spustí overenie znova. Ak neprejde, spustí beh „repair“ (pokračovanie tej istej session) s výsledkom overenia, max. 3-krát; potom ukáže chyby používateľovi.
6. **DONE** – prehliadač + tabuľka. Zmena hodnoty v tabuľke prepíše parameter v kópii `model.py`, spustí worker a overenie bez Claude.
7. **EDITING** – chat: beh „edit“ s textom používateľa, potom znova VERIFYING.

## 5. Volanie Claude Code (agent_runner)

### 5.1 Rozhranie

```python
class AgentRunner(ABC):
    def check_environment(self) -> EnvironmentStatus: ...
    def start(self, job: AgentJob) -> AgentRun: ...      # neblokuje

@dataclass
class AgentJob:
    phase: Literal["analysis", "estimate", "model", "repair", "edit"]
    project_dir: Path
    prompt: str                    # text úlohy pre danú fázu
    session_id: str | None         # None = nová session

class AgentRun:                    # emituje AgentEvent cez callback/Qt signál
    def cancel(self) -> None: ...
    def wait(self) -> AgentResult: ...

AgentEvent = SessionStarted | AssistantText | ToolCall | ToolResult
           | Retry | PermissionDenied | Finished | Failed
```

Zvyšok appky vidí iba tieto typy. Výmena za Agent SDK alebo iný nástroj = nová implementácia `AgentRunner`.

Okrem `stream-json` MCP server zapisuje vlastné udalosti do `.drawcad/events.jsonl` (verzia vytvorená, build hotový, overenie). Appka podľa nich obnovuje 3D náhľad. Tento formát je náš a stabilný, takže živý režim nezávisí od formátu výstupu Claude Code.

### 5.2 Kontrola pri štarte

1. Nájsť `claude`: nastavenie používateľa → `PATH` → `%USERPROFILE%\.local\bin\claude.exe` (natívny inštalátor).
2. `claude --version` → zistiť verziu, požadovať minimum **2.1.318** (potrebujeme `--permission-prompts`, od 2.1.259, a pole `loginExpiresAt` v `auth status`, od 2.1.318).
3. `claude auth status` → JSON, návratový kód 0 = prihlásený, 1 = nie. Pole `authMethod`:
   - `claude.ai` alebo `oauth_token` → OK (predplatné),
   - `none` → návod na prihlásenie,
   - `api_key`, `api_key_helper`, `third_party` → upozornenie, že appka je určená na prihlásenie predplatným a API kľúč nepoužíva.
4. Ak niečo chýba, obrazovka s návodom:
   - inštalácia: `irm https://claude.ai/install.ps1 | iex` (PowerShell) alebo `winget install Anthropic.ClaudeCode`,
   - prihlásenie: tlačidlo „Otvoriť prihlásenie“ spustí v novom okne konzoly `claude auth login`,
   - tlačidlo „Skontrolovať znova“.

Git for Windows ani poppler nie sú potrebné: Claude nepoužíva shell a PDF rasterizuje appka.

### 5.3 Príkaz

Pracovný priečinok procesu = priečinok projektu. Prompt sa posiela cez **stdin** (žiadne problémy s dĺžkou a úvodzovkami v príkazovom riadku Windows).

```
claude -p
  --output-format stream-json
  --verbose
  --model <opus|sonnet, nastavenie, predvolene opus>
  --effort high
  --session-id <UUID>                  # prvý beh projektu (appka UUID vygeneruje)
  | --resume <UUID>                    # každý ďalší beh v projekte
  --tools "Read,Skill"
  --allowedTools "Read,Skill,mcp__drawcad"
  --add-dir <app>\agent_knowledge
  --permission-mode dontAsk
  --permission-prompts none
  --mcp-config <projekt>\.drawcad\mcp.json
  --strict-mcp-config
  --setting-sources project
  --append-system-prompt-file <app>\agent_runner\prompts\<fáza>.md
  --max-turns <analysis 40, model 150, edit 80>
```

Zdôvodnenie prepínačov:

| Prepínač | Prečo |
|---|---|
| `--output-format stream-json --verbose` | riadkový JSON po správach; `--verbose` je pre `stream-json` v `-p` potrebný |
| `--session-id` / `--resume` | jedna session na projekt, takže pri opravách a chate Claude pozná kontext výkresu |
| `--tools "Read,Skill"` | z vstavaných nástrojov iba čítanie (obrázky výkresu) a načítanie skills; žiadny Bash/PowerShell, Write, WebFetch |
| `--allowedTools "Read,Skill,mcp__drawcad"` | povolí bez otázky čítanie, skills a všetky nástroje nášho MCP servera |
| `--add-dir <app>\agent_knowledge` | sprístupní skills dodané s appkou (`.claude/skills/` v tom priečinku), kap. 6a |
| `--permission-mode dontAsk` | všetko ostatné sa zamietne bez čakania |
| `--permission-prompts none` | beh nikdy nečaká na odpoveď človeka (napr. `AskUserQuestion` sa odstráni) |
| `--mcp-config` + `--strict-mcp-config` | načíta iba náš server, nie MCP servery používateľa |
| `--setting-sources project` | nenačíta používateľove nastavenia a hooky z `~/.claude`; v priečinku projektu žiadne `.claude/` nie je |
| `--append-system-prompt-file` | pravidlá fázy (kontrakt `model.py`, postup po prvkoch, povinné overenie) |
| `--max-turns` | poistka proti zacykleniu |

Zámerne **nepoužívame**:

- `--bare`: podľa dokumentácie v ňom Claude Code nepoužíva prihlásenie cez claude.ai, iba API kľúč. To je v rozpore so zadaním.
- `--json-schema`: analýzu validuje náš nástroj `write_analysis`, ktorý Claudovi vráti presné chyby a ten ich opraví v tom istom behu.
- `--max-budget-usd`: pri predplatnom nemá význam.

Prostredie procesu: kópia prostredia appky **bez** `ANTHROPIC_API_KEY`, `ANTHROPIC_AUTH_TOKEN`, `ANTHROPIC_BASE_URL`, `CLAUDE_CODE_USE_BEDROCK`, `CLAUDE_CODE_USE_VERTEX`, `CLAUDE_CODE_USE_FOUNDRY`, aby sa vždy použilo prihlásenie predplatným.

`.drawcad\mcp.json` generuje appka pred každým behom:

```json
{
  "mcpServers": {
    "drawcad": {
      "type": "stdio",
      "command": "C:\\Program Files\\DrawCAD\\runtime\\python.exe",
      "args": ["-I", "-m", "drawcad.agent_tools", "--project", "C:\\Users\\...\\Projekt"],
      "env": { "DRAWCAD_PHASE": "model" }
    }
  }
}
```

### 5.4 Spracovanie výstupu

Každý riadok stdout je JSON; surový riadok sa uloží do `logs/agent-<čas>-<fáza>.jsonl`. Používame:

| `type` / `subtype` | Použitie |
|---|---|
| `system` / `init` | `session_id`, `model`, stav `mcp_servers`: ak `drawcad` nie je `connected`, beh sa zruší s chybou |
| `assistant` | bloky `text` → log krokov; bloky `tool_use` → „Claude volá build…“ |
| `user` | bloky `tool_result` → výsledok nástroja do logu |
| `system` / `api_retry` | „Opakujem pokus (rate_limit/overloaded)…“; `error: rate_limit` → hláška o limite predplatného |
| `system` / `permission_denied` | zapíše sa do logu (znamená chybu v promptoch alebo pokus mimo pravidiel) |
| `result` | koniec behu: `subtype` (`success` alebo chyba, napr. limit ťahov), `is_error`, `num_turns`, `session_id`, `permission_denials` |

Neznáme typy správ sa ignorujú (dopredná kompatibilita). Čiastkové tokeny (`--include-partial-messages`) nepotrebujeme.

### 5.5 Zrušenie a chyby

- Zrušiť: ukončiť celý strom procesov (Job Object). Session zostáva, ďalší beh môže pokračovať cez `--resume`. Worker má vlastný limit, takže nič nevisí.
- Nenulový návratový kód bez `result` → chyba behu, zobrazí sa posledných 50 riadkov stderr.
- Po návrate používateľa k staršej verzii appka do ďalšieho promptu doplní „Model bol vrátený na verziu 0007, aktuálny obsah model.py je …“.

## 6. Nástroje pre Claude (MCP server `drawcad`)

Server beží ako podproces Claude Code (stdio), vie iba o jednom priečinku projektu a všetky cesty kontroluje voči nemu.

| Nástroj | Fáza | Čo robí |
|---|---|---|
| `get_context()` | všetky | režim, poznámka, zoznam vstupných obrázkov, vyriešené chýbajúce údaje, aktuálna verzia |
| `write_analysis(analysis)` | analysis, estimate | validácia Pydantic schémou + logické kontroly (jedinečné id, odkazy na prvky); pri chybe vráti zoznam chýb, inak uloží |
| `write_model(source, step)` | model, repair, edit | kontrola kontraktu (blok parametrov, `build()`, `CHECKS`), uloží, vytvorí verziu |
| `edit_model(old_text, new_text, step)` | model, repair, edit | ako `Edit`: text musí byť v súbore práve raz; vytvorí verziu |
| `build()` | model, repair, edit | spustí worker (limit 60 s), vráti: OK/chyba + traceback, objem, obálku, počet telies, platnosť, uzavretosť |
| `verify()` | model, repair, edit | overovač z kap. 9, vráti tabuľku odchýlok a nepokryté rozmery |
| `render_views(views)` | model, repair, edit | PNG spredu/zhora/zboku/izometria, vráti ich ako obrázky, takže ich Claude priamo vidí |
| `check_printability()` | fáza 3 | min. hrúbka steny, previsy; iba upozornenie |

Doplnkové nástroje z kap. 6a: `lookup_standard`, `measure`, `section`, `draw_views`.

Výhody oproti vstavaným nástrojom Write/Edit/Bash: Claude nemôže písať mimo projekt ani spúšťať ľubovoľné príkazy, každý zápis je validovaná verzia a nepotrebujeme Git Bash.

## 6a. Znalosti pre Claude: skills a normy v kóde

Existuje niekoľko verejných skills pre build123d a CAD (prehľad nižšie). Nepreberáme ich celé, lebo každý predpokladá iný postup (shell, vlastný CLI, web). Rozdelíme ich obsah na dve časti:

- **znalosti** (ako čítať výkres, ako písať build123d) → vlastné skills v Markdown, ktoré Claude načíta, až keď ich potrebuje,
- **postupy a tabuľky** (normy, meranie, rezy, porovnanie s výkresom) → deterministický kód v appke, sprístupnený ako MCP nástroje. Výsledok tak nezávisí od toho, či si Claude správne zapamätal tabuľku.

### Skills dodané s appkou

V `src/drawcad/agent_knowledge/.claude/skills/`, načítané cez `--add-dir`:

| Skill | Obsah |
|---|---|
| `reading-drawings` | premietanie (1. a 3. uhol, ISO 128/ISO 5456), pohľady, rezy A-A, detaily, skryté hrany; symboly ⌀, R, SR, M, □, ⌴ (zahĺbenie), ⌵ (záhlbník), ↧ (hĺbka), „2x“, „TYP.“, „x45°“; reťazce a základne kót; GD&T rámčeky (do reportu, nemodelujú sa); overenie mierky v pixeloch; typické chyby (zámena ⌀ a R, pohľad zrkadlovo) |
| `build123d-modeling` | postup po prvkoch, `BuildPart`/`BuildSketch`, `Locations`, `Mode.SUBTRACT`, `Hole`/`CounterBoreHole`/`CounterSinkHole`, výber hrán pre zaoblenie a skosenie, poradie operácií (zaoblenia nakoniec), časté chyby a ich hlásenia z OCCT |
| `drawcad-contract` | kontrakt `model.py` (kap. 8), `feature()`, `CHECKS` s príkladmi pre každý typ kóty |
| `estimating-missing` | ako odhadovať chýbajúce údaje: z iných kót, mierky v pixeloch, symetrie, normových hodnôt; ako určiť istotu |

Systémový prompt fázy (`--append-system-prompt-file`) ostáva krátky a na skills iba odkazuje.

### Normy ako kód (`cad/standards/`), nástroj `lookup_standard`

| Tabuľka | Použitie |
|---|---|
| ISO 261 / ISO 724: metrické závity, stúpanie, jadrový priemer, vrták pre závit | modelovanie závitu na jadrový priemer, report |
| ISO 273: priechodné diery (jemná/stredná/hrubá) | odhad „diera pre M4“ |
| ISO 4762 / DIN 974: zahĺbenia pre skrutky s valcovou hlavou | `CounterBoreHole` |
| ISO 10642: záhlbníky | `CounterSinkHole` |
| ISO 2768-1 (f, m, c, v): všeobecné tolerancie dĺžok, polomerov, uhlov | tolerancie v tabuľke a reporte |
| ISO 286-2: základné úchylky a triedy IT (H7, h6, …) | prevod `fit` na `upper`/`lower` |

Claude sa normových hodnôt nepýta pamäte: zavolá `lookup_standard("clearance_hole", size="M4", class="medium")` a v analýze uvedie `source: "standard"`.

### Meranie a kontrola podľa výkresu

| Nástroj | Čo robí | Odkiaľ myšlienka |
|---|---|---|
| `measure(query)` | „virtuálne posuvné meradlo“: obálka, priemer/os valca pri bode, vzdialenosť dvoch prvkov, hrúbka steny lúčom. Claude ním skúma model počas práce, overovač z kap. 9 ho používa pre `CHECKS` | code-cad |
| `section(plane, offset)` | rez telesom, vráti PNG a obrysy s rozmermi | code-cad |
| `draw_views(views)` | z modelu vytvorí 2D pohľady so skrytými hranami (OCCT HLR) v rovnakom premietaní a mierke ako vstupný výkres a vráti ich ako obrázky aj prekryté cez výrez pohľadu z výkresu | vlastné, rozšírenie render porovnania |

`draw_views` je najsilnejšia kontrola vernosti: Claude porovnáva výkres s výkresom, nie výkres s tieňovaným 3D renderom. Prekryv odhalí posunutú dieru alebo chýbajúce skosenie, na ktoré `CHECKS` nemyslel.

### Nezávislá kontrola (fáza 2, voliteľné)

Po úspešnom overení appka môže spustiť samostatný beh `claude -p` **bez** `--resume` (čistý kontext), ktorý dostane iba vstupný výkres a výstupy `draw_views`, nie `model.py`. Vráti zoznam rozdielov. Myšlienka „druhého páru očí“ pochádza z code-cad (nezávislý overovač rozmerov). Stojí to limity predplatného, preto je to prepínač.

### Regresná sada

`tests/benchmark/`: sada výkresov s ručne overenými očakávanými rozmermi. Skript spustí celý priebeh a zmeria úspešnosť (podiel rozmerov v tolerancii, počet opravných kôl). Každá zmena skills alebo promptov sa meria na nej. Myšlienka zo sád CAD-Bench a Text2CAD-Bench.

### Režim fotky (fáza 3)

Prevezmeme postup z building-3d-replicas: neisté rozmery ako pomenované parametre, mierka z jedného známeho rozmeru, porovnanie renderu modelu cez odhadnutú kameru vedľa fotky. Plné riešenie kamier a siluet je náročné, rozhodneme o ňom až vo fáze 3.

### Zdroje a licencie

| Zdroj | Licencia | Čo preberáme |
|---|---|---|
| [cristobaltormo/code-cad](https://github.com/cristobaltormo/code-cad) | MIT | virtuálne meradlo, rezy, nezávislý overovač, DFAM pravidlá pre fázu 3 |
| [davo20019/building-3d-replicas](https://github.com/davo20019/building-3d-replicas) | MIT | postup pre režim fotky |
| [earthtojake/text-to-cad](https://github.com/earthtojake/text-to-cad) | MIT | pravidlá „render a sám si pozri snímky“, deterministický model |
| [rawwerks/VibeCAD](https://github.com/rawwerks/VibeCAD) (skill build123d) | overiť | inšpirácia pre `build123d-modeling` |

Texty skills píšeme vlastné. Ak niekde prevezmeme text alebo kód, zachováme licenčnú poznámku MIT v `docs/LICENCES.md`.

## 7. Formát analysis.json

Zdrojom pravdy je Pydantic model `core/analysis_schema.py`; z neho sa generuje JSON Schema pre dokumentáciu a testy. Všetky dĺžky v mm, uhly v stupňoch.

```json
{
  "schema_version": 1,
  "mode": "drawing",
  "approximate": false,
  "units": { "source": "mm", "model": "mm" },
  "part": {
    "name": "Držiak motora",
    "description": "Plochý L-profil s dvoma montážnymi otvormi a drážkou",
    "material": "AlMgSi1",
    "purpose": "machining",
    "envelope_mm": { "x": 120.0, "y": 40.0, "z": 35.0 }
  },
  "views": [
    { "id": "V1", "source": "input/pages/page-01.png", "type": "front",
      "label": "Nárys", "scale": "1:1", "region": [120, 80, 1400, 900] },
    { "id": "V2", "source": "input/pages/page-01.png", "type": "top",
      "label": "Pôdorys", "scale": "1:1", "region": [120, 950, 1400, 1700] }
  ],
  "drawing": {
    "projection": "first_angle",
    "scale": { "declared": "1:1", "consistent": true,
               "note": "Mierka overená na kóte D1: 120 mm = 1417 px pri 300 dpi" },
    "general_tolerance": "ISO 2768-m",
    "title_block": { "number": "DM-001", "revision": "B" }
  },
  "dimensions": [
    { "id": "D1", "name": "celková dĺžka", "kind": "linear",
      "value": 120.0, "tolerance": { "type": "general" },
      "belongs_to": "F1", "view": "V1",
      "source": "drawing", "confidence": 1.0 },
    { "id": "D4", "name": "priemer montážneho otvoru", "kind": "diameter",
      "value": 6.6, "tolerance": { "type": "limits", "upper": 0.1, "lower": 0.0 },
      "belongs_to": "F2", "view": "V2", "source": "drawing", "confidence": 1.0 },
    { "id": "D9", "name": "uloženie čapu", "kind": "diameter",
      "value": 10.0, "tolerance": { "type": "fit", "fit": "H7", "upper": 0.015, "lower": 0.0 },
      "belongs_to": "F4", "view": "V1", "source": "drawing", "confidence": 1.0 },
    { "id": "D12", "name": "hĺbka drážky B", "kind": "depth",
      "value": null, "tolerance": { "type": "general" },
      "belongs_to": "F3", "view": "V1", "source": "missing", "confidence": null }
  ],
  "features": [
    { "id": "F1", "type": "base", "description": "Základné teleso L-profilu",
      "dimensions": ["D1", "D2", "D3"] },
    { "id": "F2", "type": "hole", "description": "Montážne otvory 2x",
      "count": 2, "through": true,
      "pattern": { "type": "linear", "count": 2, "pitch_dim": "D6" },
      "dimensions": ["D4", "D5", "D6"] },
    { "id": "F3", "type": "slot", "description": "Drážka B", "dimensions": ["D10", "D11", "D12"] },
    { "id": "F4", "type": "hole", "description": "Otvor pre čap", "dimensions": ["D9"] },
    { "id": "F5", "type": "thread", "description": "Závit M4 2x",
      "count": 2,
      "thread": { "designation": "M4x0.7", "standard": "ISO 261",
                  "length": 10.0, "modeled_as": "core_diameter", "core_diameter": 3.242 },
      "dimensions": ["D13", "D14"] },
    { "id": "F6", "type": "fillet", "description": "Zaoblenie vnútornej hrany R2",
      "dimensions": ["D15"] },
    { "id": "F7", "type": "chamfer", "description": "Skosenie 0,5x45° všetky vonkajšie hrany",
      "dimensions": ["D16"] }
  ],
  "issues": [
    { "id": "I1", "kind": "missing", "severity": "blocking",
      "message": "Hĺbka drážky B nie je zakótovaná.",
      "dimension": "D12", "features": ["F3"],
      "estimate": null, "resolution": null },
    { "id": "I2", "kind": "conflict", "severity": "warning",
      "message": "Súčet reťazca kót v pôdoryse (35 + 50 + 35 = 120) sedí, ale kóta 118 v náryse mu odporuje.",
      "dimension": "D1", "features": ["F1"], "estimate": null, "resolution": null }
  ]
}
```

Pravidlá:

- `kind`: `linear | diameter | radius | angle | depth | thread | position | thickness`.
- `tolerance.type`: `general` (platí `drawing.general_tolerance`) | `symmetric` (`plus`) | `limits` (`upper`, `lower`) | `fit` (`fit`, `upper`, `lower`).
- `source`: `drawing` (odčítané) | `derived` (dopočítané z iných kót, `reasoning` povinné) | `standard` (normová hodnota, napr. diera pre M4) | `user` (zadal používateľ) | `estimated` (odhad Claude, povinné `confidence` 0–1 a `reasoning`) | `missing` (`value: null`).
- Chýbajúci údaj = rozmer so `source: "missing"` + `issue` s `kind: "missing"`. Modelovanie nezačne, kým má niektorý rozmer `value: null`.
- `issue.estimate` (po behu „estimate“): `{ "value": 4.0, "confidence": 0.6, "reasoning": "Hĺbka zodpovedá polovici hrúbky steny 8 mm, rovnako ako drážka A.", "basis": ["D2", "proporcie"] }`.
- `issue.resolution`: `{ "method": "user" | "estimated" | "stopped", "value": 4.0 }`. Po vyriešení appka prepíše `source` rozmeru na `user` alebo `estimated`.
- Režim fotky: `mode: "photo"`, `approximate: true`, aspoň jeden rozmer so `source: "user"` (známy rozmer) alebo všetky `estimated`.
- Prvok `thread`: model sa robí na jadrový priemer, typ závitu ide do reportu.

## 8. Kontrakt model.py

`model.py` musí byť čitateľný človekom a spustiteľný samostatne (`python model.py` vyexportuje STEP).

```python
"""Držiak motora DM-001 rev. B – vygenerované DrawCAD."""

from build123d import *
from drawcad_kit import check, feature

# === PARAMETERS (mm) ===
LENGTH = 120.0  # [D1] celková dĺžka
WIDTH = 40.0  # [D2] šírka
WALL = 8.0  # [D3] hrúbka steny
HOLE_D = 6.6  # [D4] priemer montážneho otvoru
SLOT_DEPTH = 4.0  # [D12] hĺbka drážky B (odhad)
# === END PARAMETERS ===

# odvodené hodnoty (nie sú v tabuľke)
HOLE_PITCH = LENGTH - 2 * 15.0


def build() -> Part:
    with BuildPart() as p:
        with feature("F1"):
            ...  # základné teleso
        with feature("F2"):
            ...  # otvory
    return p.part


CHECKS = [
    check.bbox("D1", axis="X"),
    check.diameter("D4", near=(15.0, 20.0, WALL), axis="Z"),
    check.distance("D6", a=check.hole_axis(near=(15, 20, 8)), b=check.hole_axis(near=(105, 20, 8))),
    check.thickness("D3", at=(60.0, 20.0, 4.0), direction="Z"),
    check.depth("D12", at=(60.0, 10.0, WALL), direction="-Z"),
    check.unverifiable("D16", reason="skosenie hrán, kontrola iba vizuálne"),
]

if __name__ == "__main__":
    export_step(build(), "model.step")
```

- Blok medzi `# === PARAMETERS (mm) ===` a `# === END PARAMETERS ===` obsahuje iba priradenia číselných literálov s komentárom `[Dn]`. Appka ho číta a prepisuje cez `ast`, nie regexom. Zmena v tabuľke = nová hodnota literálu + rebuild.
- `feature("F2")` zaznamená plochy vytvorené v bloku (build123d `Select.LAST`). Appka podľa toho farebne odlíši prvky s odhadnutými rozmermi.
- `CHECKS` hovorí overovaču, **kde** má merať. Hodnotu berie overovač z `analysis.json`, nie z parametrov, takže sa nedá „podvádzať“ prepísaním parametra.

## 9. Overenie modelu

Overovač (`cad/verify.py`) beží vo workeri na hotovom BRep telese:

1. **Platnosť**: `BRepCheck_Analyzer` OK, práve jedno teleso (`Solid`), uzavretý plášť, kladný objem.
2. **Rozmery**: pre každú kontrolu z `CHECKS` zmeria skutočnú geometriu (obálka, priemer valcovej plochy pri bode, vzdialenosť osí, hrúbka lúčom, hĺbka) a porovná s `value` z `analysis.json`. |odchýlka| > 0,01 mm = chyba.
3. **Pokrytie**: každý rozmer z tabuľky musí mať kontrolu alebo `unverifiable` s dôvodom. Nepokryté rozmery sú chyba; `unverifiable` sa ukážu v reporte ako „neoverené automaticky“.
4. **Render** (fáza 2): 4 pohľady do `versions/NNNN/renders/`, Claude ich porovná s výkresom cez `render_views` a výsledok zapíše do logu.

Výsledok ide do `versions/NNNN/verify.json` a do tabuľky v UI (stĺpce: id, názov, výkres, model, odchýlka, tolerancia, zdroj, stav).

## 10. 3D prehliadač

- Worker po builde zapíše teseláciu (`mesh.vtp`) a `faces.json`: pre každú plochu id, typ (rovina/valec/…), pre valce os, stred a polomer, a id prvku `Fn`.
- Ovládanie: rotácia, zoom, posun (štýl ako v bežných CAD), kocka pohľadov, štandardné pohľady.
- Rez: orezová rovina X/Y/Z s posuvníkom a vyplneným rezom.
- Meranie dvoch bodov: pick s prichytením na vrchol, stred hrany, stred kružnice (z `faces.json`, nie zo siete), výsledok dĺžka + dX/dY/dZ.
- Farby: odhadnuté prvky oranžovou, rovnaká farba v tabuľke; chyby overenia červenou.

## 11. Export

Beží vo workeri z aktuálnej verzie:

| Formát | Spôsob | Fáza |
|---|---|---|
| STEP | `export_step` (AP214, mm) | 1 |
| STL | `export_stl` s voľbou jemnosti (hrubá/štandard/jemná → lineárna a uhlová odchýlka) | 1 |
| 3MF | build123d `Mesher` | 3 |
| OBJ, GLB | teselácia → `trimesh` | 3 |

Spolu s exportom sa uloží report (`report.md`): rozmery s toleranciami, zdroje, odhady, závity, výsledok overenia.

## 12. Projekt na disku a verzie

Predvolene `Dokumenty\DrawCAD\Projekty\<dátum>_<názov>\`:

```
2026-12-13_drziak-motora/
  project.json          meta: režim, poznámka, session_id, stav, aktuálna verzia
  input/
    original/           vložené súbory bez zmeny
    pages/page-01.png   rasterizované strany a obrázky
  analysis.json         aktuálna analýza
  model.py              aktuálny model
  versions/
    0001/  model.py  analysis.json  build.json  verify.json  mesh.vtp  faces.json  renders/
    0002/  ...
  exports/
  logs/
    agent-20261213-101500-analysis.jsonl
    app.log
  .drawcad/
    mcp.json
    events.jsonl
```

- Verziu vytvorí každý zápis analýzy alebo modelu a každá zmena v tabuľke. `project.json` hovorí, ktorá je aktuálna.
- Návrat späť neprepisuje históriu: skopíruje zvolenú verziu do koreňa ako novú verziu („návrat na 0003“). Verzie sa ukladajú od fázy 1, UI histórie príde vo fáze 3.

## 13. Štruktúra repozitára

```
cad/
  README.md                    inštalácia, spustenie, prehľad architektúry
  pyproject.toml               závislosti, nástroje (ruff, pytest)
  docs/
    ARCHITECTURE.md            tento dokument
    analysis.schema.json       generované z Pydantic modelu
  src/
    drawcad/
      __main__.py              spustenie appky
      app/                     štart, konfigurácia, cesty, logovanie
      ui/
        main_window.py
        screens/               start, environment, analysis, missing, modeling, result, export
        widgets/               dimension_table, step_log, chat_panel, issue_card
        strings_en.py          všetky texty UI (angličtina)
        style.qss
      core/
        workflow.py            stavový automat
        project.py             priečinok projektu, project.json
        versions.py
        analysis_schema.py     Pydantic model analysis.json
      agent_runner/
        base.py                AgentRunner, AgentJob, AgentEvent
        claude_cli.py          implementácia cez claude -p
        environment.py         kontrola inštalácie a prihlásenia
        stream_parser.py       stream-json → AgentEvent
        prompts/               analysis.md, estimate.md, model.md, repair.md, edit.md
      agent_knowledge/
        .claude/skills/        reading-drawings, build123d-modeling, drawcad-contract, estimating-missing
      agent_tools/
        __main__.py            MCP server drawcad (stdio)
        tools.py
      cad/
        worker.py              vstupný bod podprocesu
        runner.py              spustenie s limitom, Job Object
        params.py              čítanie/prepis bloku parametrov (ast)
        verify.py  measure.py  validity.py  tessellate.py  printability.py
        section.py  hlr_views.py   rezy a 2D pohľady so skrytými hranami
        standards/             ISO 261, 273, 286, 2768, 4762, 10642 ako dáta + funkcie
      viewer/
        view_widget.py  clipping.py  measure_tool.py  offscreen.py
      export/
        exporters.py  report.py
    drawcad_kit/               knižnica pre model.py (check, feature)
  tests/
    unit/                      schéma, params, stream_parser, verify
    cad/                       vzorové model.py → build + verify
    fixtures/                  vzorové výkresy, zaznamenané stream-json výstupy
    benchmark/                 výkresy s očakávanými rozmermi na meranie úspešnosti
  packaging/windows/
    build.ps1                  zostavenie runtime + appky
    drawcad.iss                Inno Setup
```

Testy agent_runner bežia nad zaznamenanými `stream-json` výstupmi, takže CI nepotrebuje Claude Code ani prihlásenie.

## 14. Inštalátor

- Runtime: samostatný Python 3.12 (python-build-standalone cez `uv`) + všetky balíčky nainštalované do `runtime\`. Nepoužijeme PyInstaller, lebo worker a MCP server potrebujú skutočný `python.exe`.
- Spúšťač `DrawCAD.exe` (malý launcher, alebo `pythonw.exe -m drawcad` cez odkaz).
- Inno Setup: inštalácia do `%LOCALAPPDATA%\Programs\DrawCAD` (bez práv administrátora), odkaz v ponuke Štart, odinštalácia.
- Claude Code sa **nebalí** do inštalátora: inštaluje si ho používateľ (aktualizuje sa sám), appka ho iba nájde a skontroluje.
- Odhadovaná veľkosť inštalátora: 300–400 MB (OCP + VTK + Qt).
- Aktualizácie (doplnené 13. 12.): appka pri štarte zistí najnovšie GitHub Release, stiahne `DrawCAD-Setup-X.Y.Z.exe`, overí SHA-256 a spustí ho potichu s `/relaunch=1`; inštalátor prepíše program na mieste a appku znova spustí. Vydanie vznikne pushom tagu `vX.Y.Z` (musí sedieť s `__version__`).

## 15. Fázy vývoja

| Fáza | Obsah |
|---|---|
| 1 (MVP) | kontrola prostredia, režim výkresu (PDF/PNG/JPG, viac strán), analýza, chýbajúce údaje (ručne/odhad/stop), modelovanie po prvkoch, overenie rozmerov a platnosti, prehliadač (rotácia, zoom, posun, rez, meranie), export STEP a STL, verzie na disku, inštalátor |
| 2 (hotová) | živý režim v UI, render pohľadov, `draw_views` s prekryvom cez výkres, nezávislá kontrola, chat úpravy, editovateľná tabuľka rozmerov s rebuildom bez Claude |
| 3 (hotová, 0.4.0) | režim fotky, 3MF/OBJ/GLB, kontrola tlačiteľnosti, UI histórie verzií, ChatGPT cez Codex CLI, nový vzhľad |

Poradie práce vo fáze 1: (1) kostra repa, `cad` + `drawcad_kit` + overovač + `standards` + `measure` s testami na ručne písaných `model.py`; skills `reading-drawings`, `build123d-modeling`, `drawcad-contract`; (2) `agent_tools` MCP server; (3) `agent_runner` + kontrola prostredia; (4) UI a prehliadač; (5) inštalátor.

## 16. Riziká

| Riziko | Opatrenie |
|---|---|
| Zmena prepínačov alebo formátu Claude Code | všetko v `claude_cli.py`; kontrola minimálnej verzie; neznáme správy sa ignorujú; vlastný kanál `events.jsonl` |
| Limity predplatného počas dlhého modelovania | udalosť `api_retry` s `rate_limit` → jasná hláška, možnosť pokračovať neskôr cez `--resume` |
| Claude zle odčíta kótu z obrázka | tabuľka rozmerov je pred modelovaním viditeľná a editovateľná; povinné overenie; neskôr render porovnanie |
| `CHECKS` nepokryje niektoré rozmery | povinné pokrytie, inak overenie neprejde; `unverifiable` je viditeľné v reporte |
| Značkovanie plôch prvkov sa stratí po neskorších operáciách (napr. zaoblenie) | farbenie odhadov je pomôcka; tabuľka je zdroj pravdy |
| Veľkosť inštalátora | prijateľné pre CAD; prípadne neskôr VTK bez nepotrebných modulov |
| `--setting-sources project` nevylúči managed settings organizácie | to je v poriadku, iba sa prejaví v `permission_denials` |

## 17. Rozhodnutia (13. 12. 2026)

1. **Technológia**: Python + PySide6 + VTK podľa kap. 2 (voľbu nechal Matthew na návrh).
2. **Jazyk UI**: angličtina (`strings_en.py`). Dokumentácia v repe ostáva po slovensky.
3. **Model Claude**: predvolene `opus` s `--effort high`, v nastaveniach prepínateľné na `sonnet`.
4. **Distribúcia**: zatiaľ iba osobné použitie. Inštalátor sa nepodpisuje (Windows SmartScreen pri prvom spustení zobrazí upozornenie, „More info“ → „Run anyway“); licenčný prehľad stačí základný.

## 18. Fáza 2: doplnky k návrhu

- Prekryv `draw_views`: `views[].region` v analysis.json je **tesný** obdĺžnik okolo obrysu dielu v danom pohľade (bez kót). Obrys modelu sa do neho vpíše so zachovaním pomeru strán; rozdiel pomeru šírka/výška nad 2 % je varovanie pre Claude. Smery pohľadov: front = z −Y (X doprava, Z hore), top = z +Z (Y hore), right = z +X; skill `build123d-modeling` to vyžaduje aj pre orientáciu modelu.
- Úprava v tabuľke bez Claude: meniť sa dajú iba rozmery so značkou `[Dn]` v bloku parametrov. Odvodené rozmery bez vlastného parametra (napr. rozstup dier) sa po prebudovaní premerajú podľa svojho CHECK a zapíšu do analysis.json s poznámkou. Ak model po zmene nie je jedno platné teleso, zmena sa vráti.
- Nezávislá kontrola: fáza `review` s nástrojmi `get_context`, `draw_views`, `render_views`, `report_review`; vlastná session (hlavná session projektu sa nemení); výsledok v `versions/NNNN/review.json`. Zapína sa v projekte prepínačom alebo tlačidlom.
- Živý náhľad: prepínač v hlavičke projektu; vypnutý = 3D sa obnoví až po skončení behu.

## 19. Verzia 0.4.0: ChatGPT, bezchybné modely, fáza 3, nový vzhľad (16. 12. 2026)

### ChatGPT bez API (Codex CLI)

Matthew chce, aby appka fungovala s Claude aj s predplateným ChatGPT a aby sa model dal
vybrať zvlášť pre každú AI (pre ChatGPT predvolene GPT-6.3 Astra, id `gpt-6.3-astra`).

- `agent_runner/codex_cli.py` je druhá implementácia `AgentRunner`. Spúšťa
  `codex exec --json --sandbox read-only -C <projekt> --model … -c model_reasoning_effort=…
  -c approval_policy="never" -c mcp_servers.drawcad.*=… [--image=…] [resume <id>] -`
  s promptom na stdin. Codex je prihlásený účtom ChatGPT (`codex login`), premenné
  `OPENAI_API_KEY` a pod. sa odstránia, prihlásenie API kľúčom appka odmietne.
- Ten istý MCP server `drawcad` ako pri Claude: všetky zápisy a kontroly idú cez rovnaké
  nástroje, takže obe AI musia prejsť tou istou validáciou a overením.
- Codex nemá systémový prompt zo súboru ani skills: pred úlohu sa vloží `_common.md`, prompt
  fázy, krátky „adaptér“ (ako čítať názvy nástrojov a obrázky) a texty skills, ktoré fáza
  potrebuje. Pri analýze sa strany výkresu priložia ako `--image`.
- Výstup `--json` (thread.started, item.*, turn.completed/failed, error) prekladá
  `CodexParser` na tie isté `AgentEvent` ako pri Claude.
- `project.json` si pamätá `session_provider`; pri zmene AI sa začne nová session a AI dostane
  pokyn najprv si prečítať analýzu a model.
- Nastavenia: `ai_provider`, `model`/`effort` (Claude), `chatgpt_model`/`chatgpt_effort`,
  `codex_path`. `app/runners.make_runner` vytvorí runner podľa nich; zmena platí hneď.
- Neoverené naživo: skutočný beh so skutočným Codex CLI (v CI je náhrada `fake_codex.py`).

### Bezchybné modely

| Vrstva | Kde | Čo robí |
|---|---|---|
| Čistenie zdroja | `cad/sanitize.py` | Markdown, CRLF, tabulátory, typografické znaky mimo reťazcov, chýbajúce importy |
| Kontrakt a bezpečnosť | `cad/sanitize.py` | syntax s riadkom, povolené importy, zakázané volania, `build()`, `CHECKS` bez duplicít a neznámych kót |
| Rady k chybám | `cad/hints.py` | typické chyby build123d/OCCT (zaoblenia, booleany, prázdne skice …) → rada pre AI |
| Geometria | `cad/validity.py` | varovania (krátke hrany, úlomky plôch), liečenie (spojenie dotýkajúcich sa telies, ShapeFix) len pri nezmenenom objeme |
| Oprava | `core/workflow.failure_report` | AI dostane chybu, traceback, problémy telesa a rady |
| Export | `export/exporters.py`, `export/mesh.py` | iba overená verzia; každý súbor sa načíta späť a skontroluje, inak sa zmaže |

### Fáza 3

- Export STEP, STL, 3MF (vlastný zápis jadra 3MF v mm), OBJ, GLB (glTF 2.0, metre, Y hore).
- Kontrola 3D tlače (`cad/printability.py`, nástroj `check_printability`, tlačidlo v UI):
  rozmery vs. tlačiareň v najlepšej orientácii, najtenšia stena (lúče z bodov na plochách),
  previsy nad 45°, malé diery. Iba rada, model nikdy nezhodí.
- História verzií (okno History): zoznam, výsledok overenia, návrat = nová verzia + overenie;
  ďalšia zmena cez chat AI povie, na ktorú verziu sa vrátilo.
- Režim fotky: prepínač na úvodnej obrazovke, známy rozmer, pravidlá v `prompts/analysis.md`.

### Nový vzhľad

Tmavá „blueprint“ téma (`ui/style.qss`, `ui/theme.py`), logo (`ui/assets/logo.svg`, ikona
okna, inštalátora a odkazov), úvodná obrazovka s mriežkou výkresu a veľkou plochou na
pretiahnutie súborov, odznak AI s modelom v hlavičke, priebeh krokov projektu
(Read › Your input › Model › Verify › Verified), okno nastavení s kartou pre každú AI.

### Nastavenia, export logu a hlásenie chyby (18. 12. 2026)

- Nastavenia majú tri karty (`ui/widgets/settings_dialog.py`):
  - **AI assistant**: karta pre Claude aj ChatGPT so stavom prihlásenia (kontrola beží
    na pozadí cez `check_environment` danej AI), tlačidlá Sign in a Test connection,
    model zo zoznamu (dá sa aj napísať iné id), náročnosť uvažovania, cesta k programu.
  - **Modelling**: zobrazované jednotky (mm/in) a počet desatinných miest (len zobrazenie
    v tabuľke kót a pri meraní; model a exporty sú vždy v mm), predvolená všeobecná
    tolerancia (doplní sa do analýzy, keď ju výkres neuvádza, a zapíše sa do krokov),
    predvolený formát exportu a jemnosť siete.
  - **General**: priečinok projektov, časový limit stavby, kontrola aktualizácií pri štarte,
    vzhľad tmavý/svetlý a veľkosť písma (`theme.stylesheet(name, font_scale)`; svetlá téma je
    ten istý `style.qss` s farbami cez `LIGHT_MAP`).
  Nastavenia tlačiarne sa zámerne nepridávali (3D tlač rieši používateľ inde).
- **Export log** (hlavička okna): jeden zip (`core/diagnostics.build_report`) so správou
  (verzia, systém, AI a model, stav prihlásenia, kroky, posledná chyba stavby), nastaveniami,
  `project.json`, `analysis.json`, `model.py`, posledných 5 verzií, logmi AI (do 8 MB),
  udalosťami a promptmi. Vstupné výkresy a exporty sa nepribaľujú. Kroky sa priebežne
  zapisujú aj do `logs/steps.log`.
- **Hlásenie chyby v modeli**: v chate zaškrtávadlo „This is a mistake in the model“ a
  tlačidlo „Attach 3D view“ (snímka aktuálneho 3D pohľadu). Úloha `tasks.mistake_task`
  berie popis ako nápovedu, nie fakt: AI si miesto priblíži na výkrese, porovná s modelom
  (`draw_views`, `render_views`, `measure`), pri zle prečítanej kóte najprv opraví analýzu
  a skončí správou „Fixed: …“ alebo „Not a mistake: …“ s odkazom na pohľad a kótu výkresu.
