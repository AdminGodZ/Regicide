export const SITE = "https://regicide.admingod.ch";
export const REPO = "https://github.com/AdminGodZ/Regicide";
export const VERSION = "1.0.0";
/**
 * False until v1.0.0 is on GitHub with its files: the download buttons say "coming" and the page shows how to
 * build from source. Set it to true in the release's pull request.
 */
export const RELEASED = false;
export const RELEASE_PAGE = `${REPO}/releases/tag/v${VERSION}`;
export const EVIDENCE = `${REPO}/blob/master/docs/EVIDENCE.md`;
export const EGDB_GUIDE = `${REPO}/blob/master/src/egdb/README.md`;
export const AUTHOR_SITE = "https://admingod.ch";

export const blob = (path: string, ref = "master") => `${REPO}/blob/${ref}/${path}`;
export const tree = (path: string, ref = "master") => `${REPO}/tree/${ref}/${path}`;
