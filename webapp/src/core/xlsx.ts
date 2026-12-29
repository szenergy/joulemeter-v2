/** Writes the few parts of an xlsx file that a table needs, row by row. */

import { ZipWriter, type Output } from "./zip.ts";

/** Excel's limit, with the header row. */
export const MAX_SHEET_ROWS = 1_048_576;

const HEAD = '<?xml version="1.0" encoding="UTF-8" standalone="yes"?>\n';
const MAIN = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
const RELATIONS = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
const PACKAGE = "http://schemas.openxmlformats.org/package/2006";
const TYPES = "application/vnd.openxmlformats-officedocument.spreadsheetml";

const STYLES = `${HEAD}<styleSheet xmlns="${MAIN}"><numFmts count="1"><numFmt numFmtId="164" formatCode="yyyy\\-mm\\-dd\\ hh:mm:ss.000"/></numFmts>\
<fonts count="2"><font><sz val="11"/><name val="Calibri"/></font><font><b/><sz val="11"/><name val="Calibri"/></font></fonts>\
<fills count="2"><fill><patternFill patternType="none"/></fill><fill><patternFill patternType="gray125"/></fill></fills>\
<borders count="1"><border><left/><right/><top/><bottom/><diagonal/></border></borders>\
<cellStyleXfs count="1"><xf numFmtId="0" fontId="0" fillId="0" borderId="0"/></cellStyleXfs>\
<cellXfs count="3"><xf numFmtId="0" fontId="0" fillId="0" borderId="0" xfId="0"/>\
<xf numFmtId="164" fontId="0" fillId="0" borderId="0" xfId="0" applyNumberFormat="1"/>\
<xf numFmtId="0" fontId="1" fillId="0" borderId="0" xfId="0" applyFont="1"/></cellXfs>\
<cellStyles count="1"><cellStyle name="Normal" xfId="0" builtinId="0"/></cellStyles></styleSheet>`;

const DATE_STYLE = 1;
const HEADER_STYLE = 2;

export function escapeXml(text: string): string {
  return text
    .replace(/[\0-\x08\x0b\x0c\x0e-\x1f]/g, "")
    .replaceAll("&", "&amp;")
    .replaceAll("<", "&lt;")
    .replaceAll(">", "&gt;")
    .replaceAll('"', "&quot;");
}

/** 0 → A, 26 → AA */
export function columnName(index: number): string {
  let name = "";
  for (let i = index + 1; i > 0; i = Math.floor((i - 1) / 26)) name = String.fromCharCode(65 + ((i - 1) % 26)) + name;
  return name;
}

export class XlsxWriter {
  private readonly zip: ZipWriter;
  private readonly encoder = new TextEncoder();
  private readonly sheets: string[] = [];
  private columns: string[] = [];
  private text = "";
  private rowNumber = 0;

  constructor(output: Output) {
    this.zip = new ZipWriter(output);
  }

  /** With the header row. */
  get rowsInSheet(): number {
    return this.rowNumber;
  }
  get pendingLength(): number {
    return this.text.length;
  }

  async startSheet(name: string, headers: string[], widths: number[]): Promise<void> {
    this.sheets.push(name);
    this.columns = headers.map((_, i) => columnName(i));
    this.rowNumber = 0;
    await this.zip.start(`xl/worksheets/sheet${this.sheets.length}.xml`);
    const cols = widths.map((width, i) => `<col min="${i + 1}" max="${i + 1}" width="${width}" customWidth="1"/>`).join("");
    this.text = `${HEAD}<worksheet xmlns="${MAIN}"><sheetViews><sheetView workbookViewId="0"><pane ySplit="1" topLeftCell="A2" activePane="bottomLeft" state="frozen"/></sheetView></sheetViews><cols>${cols}</cols><sheetData>`;
    this.startRow();
    headers.forEach((header, i) => this.textCell(i, header, HEADER_STYLE));
    this.endRow();
  }

  startRow(): void {
    this.text += `<row r="${++this.rowNumber}">`;
  }
  numberCell(column: number, value: string | number): void {
    this.text += `<c r="${this.columns[column]}${this.rowNumber}"><v>${value}</v></c>`;
  }
  /** µs since 1970 in local time. Excel counts days since 1899-12-30. */
  dateCell(column: number, us: number): void {
    this.text += `<c r="${this.columns[column]}${this.rowNumber}" s="${DATE_STYLE}"><v>${(us / 86_400e6 + 25_569).toFixed(10)}</v></c>`;
  }
  textCell(column: number, text: string, style = 0): void {
    this.text += `<c r="${this.columns[column]}${this.rowNumber}" t="inlineStr"${style ? ` s="${style}"` : ""}><is><t xml:space="preserve">${escapeXml(text)}</t></is></c>`;
  }
  endRow(): void {
    this.text += "</row>";
  }

  async flush(): Promise<void> {
    const bytes = this.encoder.encode(this.text);
    this.text = "";
    await this.zip.write(bytes);
  }

  async endSheet(): Promise<void> {
    this.text += "</sheetData></worksheet>";
    await this.flush();
    await this.zip.end();
  }

  async finish(): Promise<void> {
    const { sheets, zip } = this;
    const each = (part: (name: string, number: number) => string) => sheets.map((name, i) => part(name, i + 1)).join("");
    await zip.add("xl/styles.xml", STYLES);
    await zip.add(
      "xl/workbook.xml",
      `${HEAD}<workbook xmlns="${MAIN}" xmlns:r="${RELATIONS}"><sheets>${each((name, i) => `<sheet name="${escapeXml(name)}" sheetId="${i}" r:id="rId${i}"/>`)}</sheets></workbook>`,
    );
    await zip.add(
      "xl/_rels/workbook.xml.rels",
      `${HEAD}<Relationships xmlns="${PACKAGE}/relationships">${each((_, i) => `<Relationship Id="rId${i}" Type="${RELATIONS}/worksheet" Target="worksheets/sheet${i}.xml"/>`)}<Relationship Id="rId${sheets.length + 1}" Type="${RELATIONS}/styles" Target="styles.xml"/></Relationships>`,
    );
    await zip.add(
      "_rels/.rels",
      `${HEAD}<Relationships xmlns="${PACKAGE}/relationships"><Relationship Id="rId1" Type="${RELATIONS}/officeDocument" Target="xl/workbook.xml"/></Relationships>`,
    );
    await zip.add(
      "[Content_Types].xml",
      `${HEAD}<Types xmlns="${PACKAGE}/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="xml" ContentType="application/xml"/><Override PartName="/xl/workbook.xml" ContentType="${TYPES}.sheet.main+xml"/><Override PartName="/xl/styles.xml" ContentType="${TYPES}.styles+xml"/>${each((_, i) => `<Override PartName="/xl/worksheets/sheet${i}.xml" ContentType="${TYPES}.worksheet+xml"/>`)}</Types>`,
    );
    await zip.finish();
  }
}
