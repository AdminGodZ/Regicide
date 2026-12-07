export const SITE = "https://regicide.admingod.ch";
export const REPO = "https://github.com/AdminGodZ/Regicide";
export const VERSION = "1.0.0";
/**
 * True once v{VERSION} is on GitHub with its files (made by .github/workflows/release.yml and packaging/package.sh).
 * False, the download buttons say "coming" and the page shows how to build from source.
 */
export const RELEASED = true;
export const RELEASE_PAGE = `${REPO}/releases/tag/v${VERSION}`;
/** A file of the release, by its platform part: `regicide-<version>-<platform>`. */
export const download = (platform: string) =>
  `${REPO}/releases/download/v${VERSION}/regicide-${VERSION}-${platform}${platform.startsWith("windows") ? ".zip" : ".tar.gz"}`;
export const EVIDENCE = `${REPO}/blob/master/docs/EVIDENCE.md`;
export const EGDB_GUIDE = `${REPO}/blob/master/src/egdb/README.md`;
export const AUTHOR_SITE = "https://admingod.ch";

export const blob = (path: string, ref = "master") => `${REPO}/blob/${ref}/${path}`;
export const tree = (path: string, ref = "master") => `${REPO}/tree/${ref}/${path}`;
