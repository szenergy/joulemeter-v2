declare const __APP_VERSION__: string;

// The File System Access API, which only Chromium browsers have
interface FilePickerType {
  description: string;
  accept: Record<string, string[]>;
}
interface Window {
  showSaveFilePicker(options?: { suggestedName?: string; types?: FilePickerType[] }): Promise<FileSystemFileHandle>;
  showDirectoryPicker(options?: { id?: string; mode?: "read" | "readwrite" }): Promise<FileSystemDirectoryHandle>;
}
