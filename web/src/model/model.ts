// Schema → UI model: widget inference (DESIGN.md §4), hints (§5) and layout
// (§6.1). Pure functions, shared by every page and view.

import { parseConditions, resolvePath, type Condition } from './conditions';
import { decimalsOf, formatValue, humanize } from './format';
import { isEntry, isSubEntry } from './menu';
import { higher, isUnder, joinPath, parentPath, type Hint, type Level, type Schema } from './schema';

export type Widget =
  | 'toggle'
  | 'checkbox'
  | 'led'
  | 'slider'
  | 'knob'
  | 'number'
  | 'stepper'
  | 'readout'
  | 'bar'
  | 'gauge'
  | 'chart'
  | 'segmented'
  | 'select'
  | 'radio'
  | 'text'
  | 'password'
  | 'textarea'
  | 'color'
  | 'flags'
  | 'timezone'
  | 'button'
  | 'hold'
  | 'json'
  | 'events'
  | 'log'
  | 'table'
  | 'list'
  | 'file'
  | 'link'
  | 'files'
  // A custom element (DESIGN.md §9.8): any name with a hyphen.
  | `${string}-${string}`;

// Custom element names: lowercase, starting with a letter, with a hyphen
// (the HTML rule).
export const isElement = (w: unknown): w is `${string}-${string}` =>
  typeof w === 'string' && /^[a-z][a-z0-9._]*-[a-z0-9._-]*$/.test(w);

// A file browser (ui.widget "files", DESIGN.md §4.1) takes its object
// whole, as a custom element does.
export const whole = (s: Schema) => isElement(s.ui?.widget) || (s.type === 'object' && s.ui?.widget === 'files');

export interface Option {
  value: string;
  label: string;
}

interface Base {
  name: string;
  path: string;
  label: string;
  description?: string;
  icon?: string;
  advanced: boolean;
  hidden: boolean;
  visibleWhen?: Condition[];
  enabledWhen?: Condition[];
  // The level changing it takes, when above public (TesserAPI §13.1).
  access?: Level;
}

// ui.toast on an event (DESIGN.md §5.2): true, or the notification's kind.
export type ToastKind = 'info' | 'ok' | 'warn' | 'error';
export const toastKind = (v: unknown): ToastKind | undefined =>
  v === true ? 'info' : (['info', 'ok', 'warn', 'error'] as unknown[]).includes(v) ? (v as ToastKind) : undefined;

export interface Leaf extends Base {
  kind: 'leaf';
  widget: Widget;
  schema: Schema;
  // The value's type; for an action, its argument's type ('' without one).
  type: string;
  // The control edits the value (or the action's argument).
  editable: boolean;
  min?: number;
  max?: number;
  // ui.bounds: another value's path whose value sets these (DESIGN.md §5.2).
  bounds?: string;
  // An object argument's field: its default, to start the form from.
  default?: unknown;
  step?: number;
  unit?: string;
  precision?: number;
  format?: string;
  // Numbers: labels for some values (ui.labels "-1=none,0=off").
  labels?: Record<string, string>;
  placeholder?: string;
  maxLength?: number;
  options?: Option[];
  // A keyed list whose current keys are choices too, after `options`.
  optionsFrom?: string;
  optionsValue?: string;
  // ui.optionsLabel: the fields of a keyed list's rows a choice's label shows after its key.
  optionsLabel?: string[];
  // ui.optionsWhere: a row is a choice only if its field equals the value at path.
  optionsWhere?: { field: string; path: string };
  confirm?: string;
  // Never read back: an empty password field.
  secret?: boolean;
  // Keep-alive (DESIGN.md §7.4): a non-neutral value is re-sent every this
  // many ms while shown; a hold action repeats its true call as often.
  keepalive?: number;
  // Actions
  field?: Widget; // the argument's input, for typed actions
  params?: Leaf[]; // the fields of an object argument, paths relative to it
  value?: Hint; // the argument a `button` sends
  returns?: string;
  deferred?: boolean;
  style?: string;
  submit?: boolean;
  // Custom elements: the module script that defines it.
  script?: string;
  // Charts, events, tables
  history?: number;
  // Events: how many are kept (ui.lines).
  lines?: number;
  toast?: ToastKind;
  columns?: Leaf[];
  maxSize?: number;
  // Tables: rows can't be added or removed (fixed-length arrays).
  fixed?: boolean;
  // Tables and lists: rows move up and down (ui.reorder), where order means
  // something, like priorities.
  reorder?: boolean;
  // Keyed lists: the field naming each row.
  key?: string;
  // Indexed lists whose elements hold a secret: only the last row can be
  // removed. The rows after a removed one move down a place, and their
  // secrets, which can't be read, would stay behind for others to take.
  lastOnly?: boolean;
  // Lists: the action whose reply rows suggest new elements (ui.suggest).
  suggest?: string;
  // That action: drawn by its list, not as a button of its own (web only).
  suggests?: string;
  // Lists: the file nodes of each element (paths relative to it), on its line.
  files?: Leaf[];
  // Files: downloadable, and the type of what they hold.
  readable?: boolean;
  contentType?: string;
}

export interface Section extends Base {
  kind: 'section';
  // 1: card, 2: sub-section, 3 and more: collapsible group.
  level: number;
  items: Item[];
  advancedItems: Item[];
  // The schema stopped above this object's children: fetch them on opening.
  lazy: boolean;
  tabs: boolean;
  inline: boolean;
  collapsed: boolean;
  form: boolean;
  columns?: number;
}

export interface LinkItem extends Base {
  kind: 'link';
  remote: boolean;
  online: boolean;
  schemaHash?: string;
  // The value its row shows below its label (ui.summary), an absolute path.
  summary?: string;
}

export type Item = Leaf | Section | LinkItem;

export interface Page {
  path: string;
  label: string;
  description?: string;
  cards: Section[];
  // Buttons directly under the page, shown by its title.
  actions: Leaf[];
  columns: number;
  // Subscription parameters for the page (DESIGN.md §7.3).
  keys?: string;
  depth: number;
}

const ui = (s: Schema, key: string): Hint | undefined => s.ui?.[key];
// Nodes with a value: actions, events and files have none (TesserAPI §6.1).
const valued = (s: Schema) => s.type !== 'action' && s.type !== 'event' && s.type !== 'file';
const uiStr = (s: Schema, key: string) => (typeof s.ui?.[key] === 'string' ? (s.ui[key] as string) : undefined);
const uiNum = (s: Schema, key: string) => (typeof s.ui?.[key] === 'number' ? (s.ui[key] as number) : undefined);
const isNumeric = (t: string | undefined) => t === 'integer' || t === 'number';

// The widget for a value of type `type` (tier 0), overridden by `ui.widget`
// when it fits (tier 1). `editable` is false for read-only values.
export function inferWidget(s: Schema, type: string, editable: boolean): Widget {
  const hasRange = s.min !== undefined && s.max !== undefined;
  const hint = uiStr(s, 'widget');
  if (hint && fits(hint, s, type, editable, hasRange)) return hint as Widget;
  switch (type) {
    case 'boolean':
      return editable ? 'toggle' : 'led';
    case 'integer':
    case 'number':
      if (!editable) return 'readout';
      return hasRange && fewSteps(s, type) ? 'slider' : 'number';
    case 'string':
      if (!editable) return 'readout';
      if (uiStr(s, 'options') && !s.enum) return 'select';
      if (s.enum) {
        const labels = optionsOf(s) ?? [];
        return labels.length <= 4 && labels.every((o) => o.label.length <= 10) ? 'segmented' : 'select';
      }
      return 'text';
    default:
      return 'readout';
  }
}

// An integer's range has at most 1000 steps: an amount a slider fits, not a
// DMX universe. Decimal numbers are amounts.
const fewSteps = (s: Schema, type: string) => type !== 'integer' || (s.max! - s.min!) / (s.step || 1) <= 1000;

function fits(w: string, s: Schema, type: string, editable: boolean, hasRange: boolean): boolean {
  switch (w) {
    case 'toggle':
    case 'checkbox':
      return type === 'boolean' && editable;
    case 'led':
      return type === 'boolean';
    case 'slider':
    case 'knob':
      return isNumeric(type) && editable && hasRange;
    case 'number':
    case 'stepper':
      return isNumeric(type) && editable;
    case 'readout':
      return true;
    case 'bar':
    case 'gauge':
      return isNumeric(type) && hasRange;
    case 'chart':
      return isNumeric(type);
    case 'select':
    case 'segmented':
    case 'radio':
      return type === 'string' && (!!s.enum || !!uiStr(s, 'options')) && editable;
    case 'text':
    case 'password':
    case 'textarea':
      return type === 'string' && !s.enum && editable;
    case 'color':
      return (type === 'string' || type === 'integer') && editable;
    case 'flags':
      return type === 'integer';
    case 'timezone':
      return type === 'string' && !s.enum && editable;
    default:
      return false;
  }
}

export function optionsOf(s: Schema): Option[] | undefined {
  if (!s.enum) {
    // Choices among a keyed list's keys (ui.options), after fixed extras. A
    // writable one with a placeholder offers the empty value first, labelled
    // with it, so the value can go back to empty (DESIGN.md §5.2).
    if (!uiStr(s, 'options')) return undefined;
    const blank = uiStr(s, 'placeholder');
    const extra = uiStr(s, 'optionsExtra');
    const fixed = (extra?.split(',') ?? []).map((v) => ({ value: v.trim(), label: v.trim() }));
    return blank && s.writable ? [{ value: '', label: blank }, ...fixed] : fixed;
  }
  const labels = uiStr(s, 'labels')?.split(',');
  return s.enum.map((v, i) => ({ value: v, label: labels?.[i]?.trim() || v }));
}

// The root of the node being built: absolute condition paths are relative to
// it. Set by buildPage() and buildLeaf() for the duration of one build.
let nodeRoot = '/';
// The access level the ancestors of what is being built require.
let inherited: Level | undefined;

function base(name: string, path: string, s: Schema, parent: string): Base {
  const b: Base = {
    name,
    path,
    label: s.label ?? humanize(name),
    advanced: ui(s, 'advanced') === true,
    hidden: ui(s, 'hidden') === true,
  };
  if (s.description) b.description = s.description;
  const need = higher(inherited, s.access);
  if (need && need !== 'public') b.access = need;
  const icon = uiStr(s, 'icon');
  if (icon) b.icon = icon;
  const vis = uiStr(s, 'visibleWhen');
  if (vis) b.visibleWhen = parseConditions(vis, parent, nodeRoot);
  const en = uiStr(s, 'enabledWhen');
  if (en) b.enabledWhen = parseConditions(en, parent, nodeRoot);
  return b;
}

// `root` and `above` (the level its ancestors require) are given when
// building a leaf on its own, outside a page.
export function buildLeaf(name: string, path: string, s: Schema, parent: string, root?: string, above?: Level): Leaf {
  if (root !== undefined) {
    nodeRoot = root;
    inherited = above;
  }
  const leaf: Leaf = { ...base(name, path, s, parent), kind: 'leaf', widget: 'readout', schema: s, type: s.type, editable: false };
  if (s.min !== undefined) leaf.min = s.min;
  if (s.max !== undefined) leaf.max = s.max;
  if (s.default !== undefined) leaf.default = s.default;
  if (s.unit) leaf.unit = s.unit;
  const confirm = uiStr(s, 'confirm');
  if (confirm) leaf.confirm = confirm;
  const placeholder = uiStr(s, 'placeholder');
  if (placeholder) leaf.placeholder = placeholder;
  if (s.maxLength) leaf.maxLength = s.maxLength;

  // A custom element takes any node, objects included, as it is.
  if (whole(s)) {
    leaf.widget = s.ui!.widget as Widget;
    leaf.editable = (!!s.writable || s.type === 'action') && ui(s, 'readonly') !== true;
    const script = uiStr(s, 'script');
    if (script) leaf.script = script;
    if (s.type === 'action' && s.arg) leaf.type = s.arg;
    number(leaf, s);
    if (s.enum) leaf.options = optionsOf(s);
    return leaf;
  }
  switch (s.type) {
    case 'action':
      return action(leaf, s, parent);
    case 'event':
      // A log (ui.widget "log"): payloads as lines of text, the last 100.
      leaf.widget = uiStr(s, 'widget') === 'log' ? 'log' : 'events';
      leaf.lines = uiNum(s, 'lines') ?? (leaf.widget === 'log' ? 100 : undefined);
      leaf.toast = toastKind(ui(s, 'toast'));
      return leaf;
    case 'list': {
      // Lists say "writable" when clients may add, remove and edit elements
      // (TesserAPI): one the device fills (scan results) doesn't.
      leaf.editable = !!s.writable && ui(s, 'readonly') !== true;
      leaf.maxSize = s.maxSize;
      const cols = (leaf.columns = s.items ? columns(s.items, '') : []);
      if (s.key) leaf.key = s.key;
      else if (s.items && holdsSecret(s.items)) leaf.lastOnly = true;
      const suggest = uiStr(s, 'suggest');
      if (suggest && leaf.editable) leaf.suggest = resolvePath(suggest, parent, nodeRoot);
      // An indexed list's moved rows would leave their unwritten fields
      // (read-only, secret) behind at their index: only keyed lists move.
      if (leaf.editable && s.key && ui(s, 'reorder') === true) leaf.reorder = true;
      const children = Object.entries(s.items?.children ?? {});
      const files = children.filter(([, c]) => c.type === 'file' && ui(c, 'hidden') !== true);
      if (files.length) leaf.files = files.map(([name, c]) => buildLeaf(name, name, c, ''));
      // A row of a few short fields fits a table; anything more (nested
      // objects, conditions, wider widgets, actions and files, which a table
      // has no cell for, and elements edited as forms) is one line per
      // element that opens into the element's own controls.
      const actions = children.some(([, c]) => c.type === 'action');
      const compact =
        !actions && !files.length && !(s.items && ui(s.items, 'form')) && cols.length <= 3 && cols.every((c) => !c.path.includes('/') && !c.visibleWhen && !c.optionsFrom && TABLE_CELLS.includes(c.widget));
      leaf.widget = uiStr(s, 'widget') === 'list' || (!compact && uiStr(s, 'widget') !== 'table') ? 'list' : 'table';
      return leaf;
    }
    case 'array': {
      // Scalars: one column, or a plot of the whole array.
      const items: Schema = { type: 'number', ...s.items, writable: !!s.writable };
      leaf.editable = !!s.writable;
      leaf.maxSize = s.maxSize;
      leaf.fixed = !!s.fixed;
      if (leaf.editable && ui(s, 'reorder') === true) leaf.reorder = true;
      leaf.columns = columns(items, '');
      leaf.widget = uiStr(s, 'widget') === 'chart' && isNumeric(items.type) ? 'chart' : 'table';
      if (leaf.widget === 'chart') {
        // Its axis and formatting are the items'.
        leaf.type = items.type;
        if (items.min !== undefined) leaf.min = items.min;
        if (items.max !== undefined) leaf.max = items.max;
        if (items.unit) leaf.unit = items.unit;
        number(leaf, items);
      }
      return leaf;
    }
    case 'custom':
      leaf.widget = 'json';
      leaf.editable = !!s.writable;
      return leaf;
    case 'file':
      leaf.widget = 'file';
      leaf.editable = !!s.writable;
      leaf.readable = !!s.readable;
      leaf.maxSize = s.maxSize;
      if (s.contentType) leaf.contentType = s.contentType;
      return leaf;
    case 'remote':
      return leaf; // links are built by sections
  }
  leaf.editable = !!s.writable && ui(s, 'readonly') !== true;
  if (s.secret) leaf.secret = true;
  // A read-only value styled as a warning: a callout, usually with visibleWhen.
  // A boolean one styled as a danger: its light is red.
  const style = uiStr(s, 'style');
  if (!leaf.editable && (style === 'warning' || (style === 'danger' && s.type === 'boolean'))) leaf.style = style;
  leaf.widget = s.secret && leaf.editable && s.type === 'string' ? 'password' : inferWidget(s, s.type, leaf.editable);
  number(leaf, s);
  boundsHint(leaf, s, parent);
  choices(leaf, s, parent);
  const keepalive = uiNum(s, 'keepalive');
  if (keepalive && leaf.editable && (isNumeric(s.type) || s.type === 'boolean')) leaf.keepalive = keepalive;
  if (leaf.widget === 'chart') leaf.history = uiNum(s, 'history') ?? 60;
  return leaf;
}

// What a table cell can edit.
const TABLE_CELLS: Widget[] = ['text', 'password', 'number', 'slider', 'select', 'segmented', 'toggle', 'readout', 'led'];

// An enum's options, or a keyed list's keys (ui.options, a path resolved
// like a condition's) after fixed extras (ui.optionsExtra).
function choices(leaf: Leaf, s: Schema, parent: string) {
  const options = optionsOf(s);
  if (options) leaf.options = options;
  const from = uiStr(s, 'options');
  if (from && !s.enum && leaf.type === 'string') {
    leaf.optionsFrom = resolvePath(from, parent, nodeRoot);
    // Among an object's children: the field of their schemas the choice
    // writes (a remote node's "id", its MAC), instead of their names.
    const by = uiStr(s, 'optionsValue');
    if (by) leaf.optionsValue = by;
    const fields = uiStr(s, 'optionsLabel');
    if (fields) leaf.optionsLabel = fields.split(',').map((f) => f.trim()).filter(Boolean);
    // "<row field>=<path>", the path resolved like a condition's (DESIGN.md §5.2).
    const where = /^\s*([^=\s]+)\s*=\s*(.+?)\s*$/.exec(uiStr(s, 'optionsWhere') ?? '');
    if (where) leaf.optionsWhere = { field: where[1], path: resolvePath(where[2], parent, nodeRoot) };
  }
}

// Whether a keyed list's row is a choice under ui.optionsWhere: its field
// equals the value at the path (`want`), or there is no such condition.
export function rowMatches(row: Record<string, unknown>, where: Leaf['optionsWhere'], want: unknown): boolean {
  return !where || row[where.field] === want;
}

// A choice's label from a keyed list's row (ui.optionsLabel): its key, then
// the named fields as values are shown elsewhere (units included), empty
// ones skipped, joined by " | ". `items` is the row's schema.
export function choiceLabel(key: string, row: Record<string, unknown>, fields: string[], items?: Schema): string {
  const parts = [key];
  for (const f of fields) {
    const v = row[f];
    if (v === undefined || v === null || v === '') continue;
    const leaf = buildLeaf(f, '', items?.children?.[f] ?? { type: typeof v === 'number' ? 'number' : 'string' }, '');
    parts.push(formatValue(v, leaf));
  }
  return parts.join(' | ');
}

function number(leaf: Leaf, s: Schema) {
  // An instant as a string (ISO 8601): ui.format "datetime".
  if (leaf.type === 'string' && uiStr(s, 'format') === 'datetime') leaf.format = 'datetime';
  if (!isNumeric(leaf.type)) return;
  leaf.step = s.step ?? (leaf.type === 'integer' ? 1 : undefined);
  leaf.precision = uiNum(s, 'precision') ?? decimalsOf(s.step) ?? (leaf.type === 'integer' ? 0 : undefined);
  const format = uiStr(s, 'format');
  if (format) leaf.format = format;
  const labels = uiStr(s, 'labels');
  if (labels?.includes('=')) leaf.labels = Object.fromEntries(labels.split(',').map((p) => [p.slice(0, p.indexOf('=')).trim(), p.slice(p.indexOf('=') + 1).trim()]));
}

// Bounds that follow another value: a path, absolute or relative to the
// value's parent, as a condition's (DESIGN.md §5.2).
function boundsHint(leaf: Leaf, s: Schema, parent: string) {
  const from = uiStr(s, 'bounds');
  if (from && isNumeric(leaf.type)) leaf.bounds = resolvePath(from, parent, nodeRoot);
}

function action(leaf: Leaf, s: Schema, parent: string): Leaf {
  leaf.deferred = !!s.deferred;
  if (s.returns) leaf.returns = s.returns;
  const style = uiStr(s, 'style');
  if (style) leaf.style = style;
  leaf.submit = ui(s, 'submit') === true;
  const arg = s.arg;
  const hint = uiStr(s, 'widget');
  leaf.widget = 'button';
  // Deferred actions taking tesser::Call& alone report an untyped argument:
  // they're buttons. Typed deferred actions get their input.
  if (!arg || (s.deferred && arg === 'any')) return leaf;
  leaf.type = arg;
  // A fixed argument: the button sends it ("$now": the browser's clock).
  if (ui(s, 'value') !== undefined) {
    leaf.value = ui(s, 'value');
    return leaf;
  }
  if (arg === 'object') {
    leaf.editable = true;
    leaf.params = s.params ? fields(s.params, '', parent) : [];
    return leaf;
  }
  if (hint === 'hold' && arg === 'boolean') {
    leaf.widget = 'hold';
    leaf.keepalive = uiNum(s, 'keepalive') ?? 300;
    return leaf;
  }
  if (arg === 'any') {
    // Raw JSON argument: only under "Advanced".
    leaf.field = 'json';
    leaf.advanced = true;
    return leaf;
  }
  leaf.editable = true;
  const argSchema: Schema = { type: arg as Schema['type'], writable: true, min: s.min, max: s.max, step: s.step, ui: s.ui };
  leaf.field = inferWidget({ ...argSchema, ui: { ...s.ui, widget: hint === 'button' ? '' : (hint ?? '') } }, arg, true);
  number(leaf, s);
  boundsHint(leaf, s, parent);
  choices(leaf, s, parent);
  return leaf;
}

// Whether an element holds a secret, however deep, hidden ones included.
function holdsSecret(s: Schema): boolean {
  return !!s.secret || (!!s.items && holdsSecret(s.items)) || Object.values(s.children ?? {}).some(holdsSecret);
}

// The leaves of a list element, flattened: nested objects contribute their
// leaves with paths relative to the element.
function columns(items: Schema, prefix: string): Leaf[] {
  const out: Leaf[] = [];
  if (items.type !== 'object') return [buildLeaf('value', '', items, '')];
  for (const [name, c] of Object.entries(items.children ?? {})) {
    const rel = prefix ? `${prefix}/${name}` : name;
    if (c.type === 'object') out.push(...columns(c, rel));
    else if (valued(c) && ui(c, 'hidden') !== true) out.push(buildLeaf(name, rel, c, ''));
  }
  return out;
}

// The inputs of an object argument: its values, nested objects flattened
// into paths relative to the argument, conditions and bounds relative to
// the action's parent.
function fields(params: Schema, prefix: string, parent: string): Leaf[] {
  const out: Leaf[] = [];
  for (const [name, c] of Object.entries(params.children ?? {})) {
    const rel = prefix ? `${prefix}/${name}` : name;
    if (c.type === 'object') out.push(...fields(c, rel, parent));
    else if (valued(c) && ui(c, 'hidden') !== true) out.push(buildLeaf(name, rel, c, parent));
  }
  return out;
}

export function link(name: string, path: string, s: Schema, parent: string): LinkItem {
  const l: LinkItem = { ...base(name, path, s, parent), kind: 'link', remote: s.type === 'remote', online: s.online !== false };
  const summary = uiStr(s, 'summary');
  if (summary && s.type === 'object') l.summary = resolvePath(summary, path, nodeRoot);
  if (s.type === 'remote') {
    if (!s.label) l.label = name;
    if (s.schema) l.schemaHash = s.schema;
    // A peer's label is in its own root schema, once fetched.
    if (s.tree?.label) l.label = s.tree.label;
    if (s.tree?.description) l.description = s.tree.description;
  }
  return l;
}

function section(name: string, path: string, s: Schema, level: number, parent: string, promoted: Section[]): Section {
  const sec: Section = {
    ...base(name, path, s, parent),
    kind: 'section',
    level,
    items: [],
    advancedItems: [],
    lazy: !s.children,
    tabs: ui(s, 'tabs') === true,
    inline: ui(s, 'inline') === true,
    collapsed: ui(s, 'collapsed') === true,
    form: ui(s, 'form') === true,
  };
  const cols = uiNum(s, 'columns');
  if (cols) sec.columns = cols;
  const above = inherited;
  inherited = higher(inherited, s.access);
  for (const [childName, c] of Object.entries(s.children ?? {})) {
    const childPath = joinPath(path, childName);
    let item: Item;
    if (c.type === 'object' && whole(c) && ui(c, 'page') !== true) {
      item = buildLeaf(childName, childPath, c, path);
    } else if (c.type === 'remote' || (c.type === 'object' && ui(c, 'page') === true)) {
      item = link(childName, childPath, c, path);
    } else if (c.type === 'object') {
      if (ui(c, 'card') === true && level >= 1) {
        // Nested below a card: its own card instead.
        promoted.push(section(childName, childPath, c, 1, path, promoted));
        continue;
      }
      item = section(childName, childPath, c, level + 1, path, promoted);
    } else {
      item = buildLeaf(childName, childPath, c, path);
    }
    (item.advanced ? sec.advancedItems : sec.items).push(item);
  }
  inherited = above;
  // One "Advanced" per card: its sub-sections' advanced items join the
  // card's, under their sub-section's title. Tabs and forms keep theirs.
  if (level === 1 && !sec.tabs) {
    for (const sub of sec.items) {
      if (sub.kind !== 'section' || sub.form || !sub.advancedItems.length) continue;
      sec.advancedItems.push({ ...sub, items: sub.advancedItems, advancedItems: [], collapsed: false });
      sub.advancedItems = [];
    }
  }
  // An action suggesting a sibling list's elements is drawn by the list.
  const all = [...sec.items, ...sec.advancedItems];
  for (const l of all) if (l.kind === 'leaf' && l.suggest) for (const a of all) if (a.path === l.suggest && a.kind === 'leaf' && a.schema.type === 'action') a.suggests = l.path;
  if (sec.form) {
    const actions = sec.items.filter((i): i is Leaf => i.kind === 'leaf' && i.schema.type === 'action');
    const submit = actions.find((a) => a.submit) ?? actions[0];
    if (submit) submit.submit = true;
  }
  return sec;
}

// The page at `path`, from the schema of the page's object. `root` is the
// path of the node it belongs to ('/', or a remote node's path).
// `above`: the level the page's ancestors require. `menu`: the page's objects
// and remote nodes are menu entries (DESIGN.md §6.3), not cards: the page
// shows its own values only.
export function buildPage(s: Schema, path: string, root = '/', t: (text: string) => string = (x) => x, above?: Level, menu = false): Page {
  const all = s;
  if (menu) s = { ...s, children: Object.fromEntries(Object.entries(s.children ?? {}).filter(([, c]) => !isEntry(c))) };
  // An object with ui.page and sub-entries (DESIGN.md §6.3): its page is their
  // index, a card of links after its own values.
  const plain = !whole(s) && !ui(s, 'form') && !ui(s, 'tabs') && !ui(s, 'inline');
  const index = !menu && s.type === 'object' && ui(s, 'page') === true && plain ? Object.entries(s.children ?? {}).filter(([, c]) => isSubEntry(c)) : [];
  if (index.length) s = { ...s, children: Object.fromEntries(Object.entries(s.children ?? {}).filter(([, c]) => !isSubEntry(c))) };
  nodeRoot = root;
  inherited = above;
  const page: Page = {
    path,
    label: s.label ?? (path === '/' ? t('Device') : root === path ? path.slice(path.lastIndexOf('/') + 1) : humanize(path.slice(path.lastIndexOf('/') + 1))),
    cards: [],
    actions: [],
    columns: uiNum(s, 'columns') ?? 3,
    depth: depthOf(s),
  };
  if (s.description) page.description = s.description;
  // A page drawn by a custom element, or a list's (a menu sub-entry): one
  // card, the element or the list, under the page's title.
  if (whole(s) || s.type === 'list' || s.type === 'array') {
    const leaf = buildLeaf(path.slice(path.lastIndexOf('/') + 1) || 'root', path, s, parentPath(path), root, above);
    leaf.label = '';
    leaf.description = undefined;
    // One card, the page's width.
    page.columns = 1;
    page.cards.push({ ...base('', path, {type: 'object'}, path), kind: 'section', level: 1, items: [leaf], advancedItems: [], lazy: false, tabs: false, inline: false, collapsed: false, form: false });
    return page;
  }
  // A form, tabs or an inline group stays one card, as on its parent's page:
  // a menu entry's page (DESIGN.md §6.3), or one with ui.page.
  if (path !== root && (ui(s, 'form') === true || ui(s, 'tabs') === true || ui(s, 'inline') === true)) {
    const promoted: Section[] = [];
    const card = section(path.slice(path.lastIndexOf('/') + 1), path, s, 1, parentPath(path), promoted);
    page.cards.push({ ...card, label: '', icon: undefined, description: undefined }, ...promoted);
    return page;
  }
  // Values directly under the page form a first, untitled card; each child
  // object is a card (advanced ones start collapsed); remote nodes get a card
  // of their own.
  const promoted: Section[] = [];
  const top = section('', path, { ...s, ui: { ...s.ui, form: false, tabs: false, inline: false } }, 0, path, promoted);
  // The page's icon and description are the page's, not its cards'.
  const first: Section = { ...top, level: 1, label: '', icon: undefined, description: undefined, items: [], advancedItems: [] };
  const nodes: Section = { ...first, label: t('Nodes'), items: [], advancedItems: [] };
  for (const item of [...top.items, ...top.advancedItems]) {
    if (item.kind === 'section') {
      if (item.advanced) item.collapsed = true;
      // Cards promoted with ui.card follow the card they come from.
      page.cards.push(item, ...promoted.filter((p) => isUnder(p.path, item.path)));
    } else if (item.kind === 'link' && item.remote) {
      nodes.items.push(item);
    } else if (item.kind === 'leaf' && (item.widget === 'list' || item.widget === 'table') && !item.advanced) {
      // A list is a card of its own, titled by it.
      page.cards.push({ ...first, path: item.path, label: item.label, description: item.description, items: [{ ...item, label: '' }], advancedItems: [] });
    } else if (item.kind === 'leaf' && item.widget === 'button' && !item.field && !item.params && !item.value && !item.advanced && !item.hidden && !item.visibleWhen && !item.suggests) {
      page.actions.push(item);
    } else {
      (item.advanced ? first.advancedItems : first.items).push(item);
    }
  }
  // Hidden values are read (they're in the subscription), never shown: a card
  // of hidden values only would be empty.
  // Only advanced values left: a collapsed card of them, last.
  if (!first.items.some((i) => !i.hidden) && first.advancedItems.length) {
    page.cards.push({ ...first, label: t('Advanced'), collapsed: true, items: first.advancedItems, advancedItems: [] });
  } else if ([...first.items, ...first.advancedItems].some((i) => !i.hidden)) page.cards.unshift(first);
  if (index.length) {
    // Gathered by ui.group: a sub-section per heading, where its first is.
    const card: Section = { ...first, items: [], advancedItems: [] };
    inherited = higher(above, s.access);
    for (const [name, c] of index) {
      const l = link(name, joinPath(path, name), c, path);
      const group = uiStr(c, 'group');
      const g = group && card.items.find((i): i is Section => i.kind === 'section' && i.label === group);
      if (!group) card.items.push(l);
      else if (g) g.items.push(l);
      else card.items.push({ ...first, label: group, level: 2, items: [l], advancedItems: [] });
    }
    page.cards.splice(page.cards[0] === first ? 1 : 0, 0, card);
  }
  if (nodes.items.length) page.cards.push(nodes);

  // Subscribe to everything shown except mirrored remote nodes, whose copies
  // would come along, and sub-pages, which subscribe themselves.
  const children = Object.entries(all.children ?? {});
  const keep = children.filter(([, c]) => !(c.type === 'remote' && c.mirror) && !(c.type === 'object' && ui(c, 'page') === true) && !(menu && isEntry(c)) && !(index.length && isSubEntry(c)));
  const read = keep.filter(([, c]) => valued(c));
  if (read.length < children.filter(([, c]) => valued(c)).length) {
    page.keys = read.map(([n]) => n).join(',');
  }
  return page;
}

// The node-wide actions (ui.placement "node") of the node at `root`, whose
// schema is `s`: anywhere in its tree read so far, not in other nodes'
// (DESIGN.md §6.7).
export function nodeActions(s: Schema, root: string): Leaf[] {
  const out: Leaf[] = [];
  const walk = (o: Schema, path: string, above?: Level) => {
    for (const [name, c] of Object.entries(o.children ?? {})) {
      const p = joinPath(path, name);
      if (c.type === 'action' && ui(c, 'placement') === 'node') out.push(buildLeaf(name, p, c, path, root, above));
      else if (c.type === 'object') walk(c, p, higher(above, c.access));
    }
  };
  walk(s, root, s.access);
  return out;
}

// A subtree rendered as one section at `level` (a view's node item).
export function buildSection(path: string, s: Schema, level: number, root = '/', above?: Level): Section {
  nodeRoot = root;
  inherited = above;
  const promoted: Section[] = [];
  const name = path.slice(path.lastIndexOf('/') + 1);
  const sec = section(name, path, s, level, parentPath(path), promoted);
  sec.items.push(...promoted.map((p) => ({ ...p, level: level + 1 })));
  return sec;
}

// Object levels below `s` that its schema expands (the `depth` that reads
// all of it). A list's elements are objects one level below it.
export function depthOf(s: Schema): number {
  // A custom element may read anything below its object.
  if (s.type === 'object' && isElement(s.ui?.widget)) return Infinity;
  if ((s.type === 'list' || s.type === 'array') && s.items) return depthOf(s.items);
  if (s.type !== 'object' || !s.children) return 0;
  let d = 0;
  for (const c of Object.values(s.children)) d = Math.max(d, depthOf(c));
  return d + 1;
}

// A card's height in rows, roughly (DESIGN.md §6.2): what placing it in a
// column weighs. Closed groups count one row; hidden items none.
export function weight(i: Item): number {
  if (i.hidden) return 0;
  if (i.kind === 'link') return 1.5;
  if (i.kind === 'section') {
    if (i.collapsed) return 1;
    const inner = i.items.map(weight);
    return 1 + (i.tabs ? Math.max(0, ...inner) : inner.reduce((a, b) => a + b, 0)) + (i.advancedItems.length ? 1 : 0);
  }
  if (isElement(i.widget)) return 8;
  return { chart: 3, table: 4, list: 4, events: 3, log: 6, gauge: 2, knob: 2, textarea: 2, json: 2.5 }[i.widget as string] ?? 1;
}

// Cards in `n` columns: each, in order, goes to the lightest column so far,
// so reading order stays roughly row by row and columns end level.
export function placeCards(cards: Section[], n: number): Section[][] {
  const cols: Section[][] = Array.from({ length: n }, () => []);
  const h: number[] = cols.map(() => 0);
  for (const c of cards) {
    const i = h.indexOf(Math.min(...h));
    cols[i].push(c);
    // The gap between cards weighs a row.
    if (weight(c)) h[i] += weight(c) + 1;
  }
  return cols;
}

// Paths that have a place on screen: errors and events for other paths go to
// the nearest of these above them (DESIGN.md §7.3, §7.4).
export function visiblePaths(page: { cards: Section[] }): Set<string> {
  const out = new Set<string>();
  const walk = (items: Item[]) => {
    for (const i of items) {
      if (i.hidden) continue;
      out.add(i.path);
      if (i.kind === 'section') walk([...i.items, ...i.advancedItems]);
    }
  };
  walk(page.cards);
  return out;
}
