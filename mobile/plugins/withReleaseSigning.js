// Expo config plugin: teach the generated android/app/build.gradle to sign release
// builds with a real keystore when one is supplied via Gradle properties, and fall
// back to the debug key when it isn't.
//
// Why a plugin and not a build.gradle edit: `expo prebuild` regenerates android/
// from scratch every run (including in CI), so any hand-edit to build.gradle is
// wiped. This runs DURING prebuild, so the change is always present.
//
// The keystore itself is never in the repo. Gradle properties provide it:
//   RELEASE_STORE_FILE      path to the .jks (relative to android/app)
//   RELEASE_STORE_PASSWORD
//   RELEASE_KEY_ALIAS
//   RELEASE_KEY_PASSWORD
// Locally: pass -P… on the gradlew command, or put them in ~/.gradle/gradle.properties.
// In CI: the workflow decodes the keystore from a secret and writes these props.
//
// When RELEASE_STORE_FILE is absent (a fork, a PR without secrets, a bare local
// build) the release type stays on the debug key so the build still succeeds.

const { withAppBuildGradle } = require('@expo/config-plugins');

const RELEASE_SIGNING_CONFIG = `
        release {
            if (project.hasProperty('RELEASE_STORE_FILE')) {
                storeFile file(RELEASE_STORE_FILE)
                storePassword RELEASE_STORE_PASSWORD
                keyAlias RELEASE_KEY_ALIAS
                keyPassword RELEASE_KEY_PASSWORD
            }
        }`;

const CONDITIONAL_SIGNING =
  "signingConfig project.hasProperty('RELEASE_STORE_FILE') ? signingConfigs.release : signingConfigs.debug";

function patch(gradle) {
  // Idempotent: prebuild may run more than once.
  if (gradle.includes('RELEASE_STORE_FILE')) return gradle;

  // 1. Add a `release` signingConfig right after `signingConfigs {`.
  gradle = gradle.replace(/signingConfigs\s*\{/, (m) => m + RELEASE_SIGNING_CONFIG);

  // 2. Point ONLY the release buildType at the conditional config. The template's
  //    `signingConfig signingConfigs.debug` appears twice — first in the debug
  //    buildType, then in release. Replace the second occurrence by position rather
  //    than by matching comment text, so this doesn't break when Expo rewors the
  //    surrounding template.
  const marker = 'signingConfig signingConfigs.debug';
  const parts = gradle.split(marker);
  if (parts.length >= 3) {
    gradle = parts[0] + marker + parts[1] + CONDITIONAL_SIGNING + parts.slice(2).join(marker);
  }
  return gradle;
}

module.exports = function withReleaseSigning(config) {
  return withAppBuildGradle(config, (cfg) => {
    if (cfg.modResults.language !== 'groovy') {
      throw new Error('withReleaseSigning expected a Groovy build.gradle');
    }
    cfg.modResults.contents = patch(cfg.modResults.contents);
    return cfg;
  });
};
