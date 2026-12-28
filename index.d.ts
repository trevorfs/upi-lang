/** Upi JavaScript interpreter (the playground engine).
 * Native-only features (HTTP/HTTPS, websites, packages) are clear
 * errors here; files are virtual and returned in `files`. */
export interface UpiRunResult {
  /** Everything the program printed with `show`, newline-terminated. */
  output: string;
  /** Virtual files written by the program, path -> contents. */
  files: Record<string, string>;
  /** Present when the program used `exit` / `exit with N`. */
  exitCode?: number;
}

export declare class UpiError extends Error {
  line?: number;
}

export declare function run(source: string): UpiRunResult;
export declare const version: string;
