// Tests for ccb_config: load, defaults, multi-error reporting, discovery.
#include "test.h"
#include "ccb_alloc.h"
#include "ccb_fs.h"
#include "ccb_diag.h"
#include "ccb_config.h"
#include "ccb_str.h"

static const char *VALID =
  "ccb_version = 1\n"
  "[project]\n"
  "name = \"hello\"\n"
  "package = \"com.example.hello\"\n"
  "version = \"1.0\"\n"
  "min_sdk = 26\n"
  "target_sdk = 35\n"
  "compile_sdk = 35\n"
  "[paths]\n"
  "manifest = \"src/main/AndroidManifest.xml\"\n"
  "res = \"src/main/res\"\n"
  "kotlin = \"src/main/kotlin\"\n";

static int has_code(ccb_diag_list *d, const char *code) {
  for (size_t i = 0; i < d->count; i++) {
    if (strcmp(d->items[i].code, code) == 0) {
      return 1;
    }
  }
  return 0;
}

#define B(rel) ccb_test_path(base, rel)

int main(void) {
  char base[256];
  ccb_test_tmpdir(base, sizeof base, "cfg");
  ccb_remove_recursive(base);
  CHECK(ccb_mkdir_p(B("proj/src/main/res")) == CCB_OK);
  CHECK(ccb_mkdir_p(B("proj/src/main/kotlin")) == CCB_OK);
  CHECK(ccb_mkdir_p(B("proj/sub/deep")) == CCB_OK);
  CHECK(ccb_write_file(B("proj/src/main/AndroidManifest.xml"), "<manifest/>", 11) == CCB_OK);
  CHECK(ccb_write_file(B("proj/ccb.toml"), VALID, strlen(VALID)) == CCB_OK);

  // Valid load + defaults + absolute paths.
  {
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    ccb_config *c = NULL;
    CHECK(ccb_config_load(B("proj/ccb.toml"), NULL, &c, &diags) == CCB_OK);
    CHECK(diags.count == 0);
    CHECK(c != NULL);
    CHECK_STR_EQ(c->name, "hello");
    CHECK_STR_EQ(c->package, "com.example.hello");
    CHECK(c->version_code == 1);
    CHECK_STR_EQ(c->build_tools, "35.0.0");
    CHECK_STR_EQ(c->variant, "debug");
    CHECK_STR_EQ(c->jvm_target, "17");
    CHECK_STR_EQ(c->debug_alias, "androiddebugkey");
    CHECK_STR_EQ(c->manifest, B("proj/src/main/AndroidManifest.xml"));
    CHECK_STR_EQ(c->build_dir, B("proj/build"));
    CHECK_STR_EQ(c->project_root, B("proj"));
    CHECK(c->has_release_signing == 0);
    ccb_config_free(c);
    ccb_diag_list_free(&diags);
  }

  // Discovery upward from a nested directory.
  {
    char *found = NULL;
    CHECK(ccb_config_discover(B("proj/sub/deep"), NULL, &found) == CCB_OK);
    CHECK_STR_EQ(found, B("proj/ccb.toml"));
    free(found);
    CHECK(ccb_config_discover(B("proj"), B("nope.toml"), &found) == CCB_ERR_CONFIG);
    CHECK(ccb_config_discover("/tmp", NULL, &found) == CCB_ERR_CONFIG);
  }

  // Invalid config: every problem reported at once.
  {
    const char *bad =
      "ccb_version = 1\n"
      "[project]\n"
      "name = \"hello\"\n"
      "version = \"1.0\"\n"
      "min_sdk = \"26\"\n"
      "target_sdk = 35\n"
      "compile_sdk = 99\n"
      "surprise = true\n"
      "[paths]\n"
      "manifest = \"src/main/Missing.xml\"\n";
    CHECK(ccb_write_file(B("bad.toml"), bad, strlen(bad)) == CCB_OK);
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    ccb_config *c = NULL;
    CHECK(ccb_config_load(B("bad.toml"), NULL, &c, &diags) == CCB_ERR_CONFIG);
    CHECK(c == NULL);
    CHECK(diags.count >= 5);
    CHECK(has_code(&diags, "CCB-E1001")); // surprise key
    CHECK(has_code(&diags, "CCB-E1004")); // missing package
    CHECK(has_code(&diags, "CCB-E1005")); // compile_sdk 99
    CHECK(has_code(&diags, "CCB-E1006")); // missing manifest file
    CHECK(has_code(&diags, "CCB-E1007")); // min_sdk wrong type
    ccb_diag_list_free(&diags);
  }

  // The removed [preview] section is rejected: the table itself and
  // any subtable fail with CCB-E1017 naming the table. The same
  // config without it loads fine.
  {
    const char *base =
      "ccb_version = 1\n"
      "[project]\n"
      "name = \"x\"\n"
      "package = \"com.x\"\n"
      "version = \"1.0\"\n"
      "min_sdk = 26\n"
      "target_sdk = 35\n"
      "compile_sdk = 35\n"
      "[paths]\n"
      "manifest = \"src/main/AndroidManifest.xml\"\n";
    const char *tables[3] = {
      "[preview]\nflow = \"flow\"\n",
      "[preview.bindings]\nopenButton = \"Open note\"\n",
      "[preview.scenario.loaded]\nbranches = \"x\"\n",
    };
    const char *names[3] = {
      "'[preview]'", "'[preview.bindings]'", "'[preview.scenario.loaded]'",
    };
    CHECK(ccb_mkdir_p(B("noprev/src/main")) == CCB_OK);
    CHECK(ccb_write_file(B("noprev/src/main/AndroidManifest.xml"), "<manifest/>", 11) == CCB_OK);
    for (size_t i = 0; i < 3; i++) {
      ccb_str toml;
      ccb_str_init(&toml);
      ccb_str_append(&toml, base);
      ccb_str_append(&toml, tables[i]);
      CHECK(ccb_write_file(B("noprev/ccb.toml"), toml.buf, toml.len) == CCB_OK);
      ccb_str_free(&toml);
      ccb_diag_list diags;
      ccb_diag_list_init(&diags);
      ccb_config *c = NULL;
      CHECK(ccb_config_load(B("noprev/ccb.toml"), NULL, &c, &diags) == CCB_ERR_CONFIG);
      CHECK(c == NULL);
      CHECK(has_code(&diags, "CCB-E1017"));
      CHECK(diags.count == 1);
      CHECK(strstr(diags.items[0].message, names[i]) != NULL);
      ccb_diag_list_free(&diags);
    }
    CHECK(ccb_write_file(B("noprev/ccb.toml"), base, strlen(base)) == CCB_OK);
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    ccb_config *c = NULL;
    CHECK(ccb_config_load(B("noprev/ccb.toml"), NULL, &c, &diags) == CCB_OK);
    CHECK(c != NULL);
    CHECK(diags.count == 0);
    ccb_config_free(c);
    ccb_diag_list_free(&diags);
  }

  // Release section requires all four fields; minify requires release.
  {
    const char *rel =
      "ccb_version = 1\n"
      "[project]\n"
      "name = \"x\"\n"
      "package = \"com.x\"\n"
      "version = \"1.0\"\n"
      "min_sdk = 26\n"
      "target_sdk = 35\n"
      "compile_sdk = 35\n"
      "[paths]\n"
      "manifest = \"src/main/AndroidManifest.xml\"\n"
      "[signing.release]\n"
      "store = \"rel.keystore\"\n"
      "[build]\n"
      "minify = true\n";
    CHECK(ccb_mkdir_p(B("rel/src/main")) == CCB_OK);
    CHECK(ccb_write_file(B("rel/src/main/AndroidManifest.xml"), "<manifest/>", 11) == CCB_OK);
    CHECK(ccb_write_file(B("rel/ccb.toml"), rel, strlen(rel)) == CCB_OK);
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    ccb_config *c = NULL;
    CHECK(ccb_config_load(B("rel/ccb.toml"), NULL, &c, &diags) == CCB_ERR_CONFIG);
    CHECK(has_code(&diags, "CCB-E1004")); // missing alias/envs (+ proguard)
    CHECK(has_code(&diags, "CCB-E1005")); // minify on debug
    CHECK(has_code(&diags, "CCB-E1006")); // missing keystore file
    ccb_diag_list_free(&diags);
  }

  // The --variant override applies before minify validation: the same
  // TOML loads fine with a "release" override.
  {
    const char *rel =
      "ccb_version = 1\n"
      "[project]\n"
      "name = \"x\"\n"
      "package = \"com.x\"\n"
      "version = \"1.0\"\n"
      "min_sdk = 26\n"
      "target_sdk = 35\n"
      "compile_sdk = 35\n"
      "[paths]\n"
      "manifest = \"src/main/AndroidManifest.xml\"\n"
      "[build]\n"
      "minify = true\n"
      "proguard_rules = \"rules.pro\"\n";
    CHECK(ccb_mkdir_p(B("ovr/src/main")) == CCB_OK);
    CHECK(ccb_write_file(B("ovr/src/main/AndroidManifest.xml"), "<manifest/>", 11) == CCB_OK);
    CHECK(ccb_write_file(B("ovr/rules.pro"), "# keep\n", 7) == CCB_OK);
    CHECK(ccb_write_file(B("ovr/ccb.toml"), rel, strlen(rel)) == CCB_OK);
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    ccb_config *c = NULL;
    CHECK(ccb_config_load(B("ovr/ccb.toml"), NULL, &c, &diags) == CCB_ERR_CONFIG);
    CHECK(has_code(&diags, "CCB-E1005")); // minify on debug
    ccb_diag_list_free(&diags);
    ccb_diag_list_init(&diags);
    c = NULL;
    CHECK(ccb_config_load(B("ovr/ccb.toml"), "release", &c, &diags) == CCB_OK);
    CHECK_STR_EQ(c->variant, "release");
    ccb_config_free(c);
    ccb_diag_list_free(&diags);
  }

  // SDK 36 is accepted; 37 is not (bug-sdk36).
  {
    const char *sdk36 =
      "ccb_version = 1\n"
      "[project]\n"
      "name = \"x\"\n"
      "package = \"com.x\"\n"
      "version = \"1.0\"\n"
      "min_sdk = 26\n"
      "target_sdk = 36\n"
      "compile_sdk = 36\n"
      "[paths]\n"
      "manifest = \"src/main/AndroidManifest.xml\"\n";
    CHECK(ccb_mkdir_p(B("sdk36/src/main")) == CCB_OK);
    CHECK(ccb_write_file(B("sdk36/src/main/AndroidManifest.xml"), "<manifest/>", 11) == CCB_OK);
    CHECK(ccb_write_file(B("sdk36/ccb.toml"), sdk36, strlen(sdk36)) == CCB_OK);
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    ccb_config *c = NULL;
    CHECK(ccb_config_load(B("sdk36/ccb.toml"), NULL, &c, &diags) == CCB_OK);
    CHECK(c->compile_sdk == 36);
    CHECK(c->target_sdk == 36);
    ccb_config_free(c);
    ccb_diag_list_free(&diags);
    const char *sdk37 =
      "ccb_version = 1\n"
      "[project]\n"
      "name = \"x\"\n"
      "package = \"com.x\"\n"
      "version = \"1.0\"\n"
      "min_sdk = 26\n"
      "target_sdk = 37\n"
      "compile_sdk = 37\n"
      "[paths]\n"
      "manifest = \"src/main/AndroidManifest.xml\"\n";
    CHECK(ccb_write_file(B("sdk36/bad.toml"), sdk37, strlen(sdk37)) == CCB_OK);
    ccb_diag_list_init(&diags);
    c = NULL;
    CHECK(ccb_config_load(B("sdk36/bad.toml"), NULL, &c, &diags) == CCB_ERR_CONFIG);
    CHECK(has_code(&diags, "CCB-E1005"));
    ccb_diag_list_free(&diags);
  }

  // New Maven/plugin keys: valid forms load, invalid forms fail
  // with CCB-E1005.
  {
    const char *good =
      "ccb_version = 1\n"
      "[project]\n"
      "name = \"x\"\n"
      "package = \"com.x\"\n"
      "version = \"1.0\"\n"
      "min_sdk = 26\n"
      "target_sdk = 35\n"
      "compile_sdk = 35\n"
      "[paths]\n"
      "manifest = \"src/main/AndroidManifest.xml\"\n"
      "[build]\n"
      "kotlin_plugins = [\"org.jetbrains.kotlin:kotlin-compose-compiler-plugin:2.4.21\"]\n"
      "kotlin_plugin_options = [\"androidx.compose.compiler.plugins.kotlin:generateFunctionKeyMetaClasses=true\"]\n"
      "[deps]\n"
      "maven = [\"com.example:lib:[1.0,2.0)\"]\n"
      "maven_repos = [\"https://repo.example.com/maven2\", \"https://priv.example.com/m2 alice env:PRIV_PASS\"]\n"
      "maven_profiles = [\"opt-in\"]\n";
    CHECK(ccb_mkdir_p(B("newkeys/src/main")) == CCB_OK);
    CHECK(ccb_write_file(B("newkeys/src/main/AndroidManifest.xml"), "<manifest/>", 11) == CCB_OK);
    CHECK(ccb_write_file(B("newkeys/ccb.toml"), good, strlen(good)) == CCB_OK);
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    ccb_config *c = NULL;
    CHECK(ccb_config_load(B("newkeys/ccb.toml"), NULL, &c, &diags) == CCB_OK);
    CHECK(c != NULL);
    CHECK(c->kotlin_plugins_count == 1);
    CHECK_STR_EQ(c->kotlin_plugins[0],
      "org.jetbrains.kotlin:kotlin-compose-compiler-plugin:2.4.21");
    CHECK(c->kotlin_plugin_options_count == 1);
    CHECK_STR_EQ(c->kotlin_plugin_options[0],
      "androidx.compose.compiler.plugins.kotlin:generateFunctionKeyMetaClasses=true");
    CHECK(c->maven_count == 1);
    CHECK_STR_EQ(c->maven[0], "com.example:lib:[1.0,2.0)");
    CHECK(c->maven_repos_count == 2);
    CHECK(c->maven_profiles_count == 1);
    CHECK_STR_EQ(c->maven_profiles[0], "opt-in");
    ccb_config_free(c);
    ccb_diag_list_free(&diags);
    static const char *bad_keys[] = {
      // Plugin coordinates must be exact versions.
      "[build]\nkotlin_plugins = [\"com.example:plug:[1.0,2.0)\"]\n",
      "[build]\nkotlin_plugins = [\"com.example:plug:1.0-SNAPSHOT\"]\n",
      // Plugin options must be plugin-id:key=value.
      "[build]\nkotlin_plugin_options = [\"some.plugin:key\"]\n",
      "[build]\nkotlin_plugin_options = [\"some.plugin:=value\"]\n",
      // Repo entries: 1 or 3 fields, http(s)/file URL, no userinfo.
      "[deps]\nmaven_repos = [\"https://repo.example.com/m2 alice\"]\n",
      "[deps]\nmaven_repos = [\"ftp://repo.example.com/m2\"]\n",
      "[deps]\nmaven_repos = [\"https://alice:secret@repo.example.com/m2\"]\n",
      "[deps]\nmaven_repos = [\"https://repo.example.com/m2 alice env:\"]\n",
    };
    for (size_t i = 0; i < sizeof(bad_keys) / sizeof(bad_keys[0]); i++) {
      ccb_str t;
      ccb_str_init(&t);
      ccb_str_append(&t,
        "ccb_version = 1\n"
        "[project]\n"
        "name = \"x\"\n"
        "package = \"com.x\"\n"
        "version = \"1.0\"\n"
        "min_sdk = 26\n"
        "target_sdk = 35\n"
        "compile_sdk = 35\n"
        "[paths]\n"
        "manifest = \"src/main/AndroidManifest.xml\"\n");
      ccb_str_append(&t, bad_keys[i]);
      char *toml = ccb_str_steal(&t);
      CHECK(ccb_write_file(B("newkeys/ccb.toml"), toml, strlen(toml)) == CCB_OK);
      free(toml);
      ccb_diag_list_init(&diags);
      c = NULL;
      CHECK(ccb_config_load(B("newkeys/ccb.toml"), NULL, &c, &diags) == CCB_ERR_CONFIG);
      CHECK(c == NULL);
      CHECK(has_code(&diags, "CCB-E1005"));
      ccb_diag_list_free(&diags);
    }
  }

  // [cmake] + [paths] java_extra: valid forms load, invalid forms
  // fail with the matching diagnostic.
  {
    const char *base_toml =
      "ccb_version = 1\n"
      "[project]\n"
      "name = \"x\"\n"
      "package = \"com.x\"\n"
      "version = \"1.0\"\n"
      "min_sdk = 26\n"
      "target_sdk = 35\n"
      "compile_sdk = 35\n"
      "[paths]\n"
      "manifest = \"src/main/AndroidManifest.xml\"\n";
    CHECK(ccb_mkdir_p(B("cmk/src/main")) == CCB_OK);
    CHECK(ccb_mkdir_p(B("cmk/vendor")) == CCB_OK);
    CHECK(ccb_mkdir_p(B("cmk/cpp")) == CCB_OK);
    CHECK(ccb_write_file(B("cmk/src/main/AndroidManifest.xml"), "<manifest/>", 11) == CCB_OK);
    CHECK(ccb_write_file(B("cmk/cpp/CMakeLists.txt"), "cmake_minimum_required(VERSION 3.22)\n", 36) == CCB_OK);
    // [cmake] without lists -> CCB-E1004.
    {
      ccb_str t;
      ccb_str_init(&t);
      ccb_str_append(&t, base_toml);
      ccb_str_append(&t, "[ndk]\nabis = [\"arm64-v8a\"]\n[cmake]\nargs = []\n");
      char *toml = ccb_str_steal(&t);
      CHECK(ccb_write_file(B("cmk/ccb.toml"), toml, strlen(toml)) == CCB_OK);
      free(toml);
      ccb_diag_list diags;
      ccb_diag_list_init(&diags);
      ccb_config *c = NULL;
      CHECK(ccb_config_load(B("cmk/ccb.toml"), NULL, &c, &diags) == CCB_ERR_CONFIG);
      CHECK(c == NULL);
      CHECK(has_code(&diags, "CCB-E1004"));
      ccb_diag_list_free(&diags);
    }
    // [cmake] without [ndk] -> CCB-E1005.
    {
      ccb_str t;
      ccb_str_init(&t);
      ccb_str_append(&t, base_toml);
      ccb_str_append(&t, "[cmake]\nlists = \"cpp/CMakeLists.txt\"\n");
      char *toml = ccb_str_steal(&t);
      CHECK(ccb_write_file(B("cmk/ccb.toml"), toml, strlen(toml)) == CCB_OK);
      free(toml);
      ccb_diag_list diags;
      ccb_diag_list_init(&diags);
      ccb_config *c = NULL;
      CHECK(ccb_config_load(B("cmk/ccb.toml"), NULL, &c, &diags) == CCB_ERR_CONFIG);
      CHECK(c == NULL);
      CHECK(has_code(&diags, "CCB-E1005"));
      ccb_diag_list_free(&diags);
    }
    // [cmake] + non-empty ndk.c_sources -> CCB-E1005.
    {
      ccb_str t;
      ccb_str_init(&t);
      ccb_str_append(&t, base_toml);
      ccb_str_append(&t, "[ndk]\nabis = [\"arm64-v8a\"]\nc_sources = [\"a.c\"]\n[cmake]\nlists = \"cpp/CMakeLists.txt\"\n");
      char *toml = ccb_str_steal(&t);
      CHECK(ccb_write_file(B("cmk/ccb.toml"), toml, strlen(toml)) == CCB_OK);
      free(toml);
      ccb_diag_list diags;
      ccb_diag_list_init(&diags);
      ccb_config *c = NULL;
      CHECK(ccb_config_load(B("cmk/ccb.toml"), NULL, &c, &diags) == CCB_ERR_CONFIG);
      CHECK(c == NULL);
      CHECK(has_code(&diags, "CCB-E1005"));
      ccb_diag_list_free(&diags);
    }
    // [cmake] unknown key -> CCB-E1001.
    {
      ccb_str t;
      ccb_str_init(&t);
      ccb_str_append(&t, base_toml);
      ccb_str_append(&t, "[ndk]\nabis = [\"arm64-v8a\"]\n[cmake]\nlists = \"cpp/CMakeLists.txt\"\npreamble = \"x\"\n");
      char *toml = ccb_str_steal(&t);
      CHECK(ccb_write_file(B("cmk/ccb.toml"), toml, strlen(toml)) == CCB_OK);
      free(toml);
      ccb_diag_list diags;
      ccb_diag_list_init(&diags);
      ccb_config *c = NULL;
      CHECK(ccb_config_load(B("cmk/ccb.toml"), NULL, &c, &diags) == CCB_ERR_CONFIG);
      CHECK(c == NULL);
      CHECK(has_code(&diags, "CCB-E1001"));
      ccb_diag_list_free(&diags);
    }
    // [paths] java_extra with a missing dir -> CCB-E1006.
    {
      ccb_str t;
      ccb_str_init(&t);
      ccb_str_append(&t, base_toml);
      ccb_str_append(&t, "java_extra = [\"nope\"]\n");
      char *toml = ccb_str_steal(&t);
      CHECK(ccb_write_file(B("cmk/ccb.toml"), toml, strlen(toml)) == CCB_OK);
      free(toml);
      ccb_diag_list diags;
      ccb_diag_list_init(&diags);
      ccb_config *c = NULL;
      CHECK(ccb_config_load(B("cmk/ccb.toml"), NULL, &c, &diags) == CCB_ERR_CONFIG);
      CHECK(c == NULL);
      CHECK(has_code(&diags, "CCB-E1006"));
      ccb_diag_list_free(&diags);
    }
    // Valid [cmake] + [paths] java_extra loads with resolved paths.
    {
      ccb_str t;
      ccb_str_init(&t);
      ccb_str_append(&t, base_toml);
      ccb_str_append(&t, "java_extra = [\"vendor\"]\n");
      ccb_str_append(&t, "[ndk]\nabis = [\"arm64-v8a\"]\n[cmake]\nlists = \"cpp/CMakeLists.txt\"\nargs = [\"-DFOO=1\"]\n");
      char *toml = ccb_str_steal(&t);
      CHECK(ccb_write_file(B("cmk/ccb.toml"), toml, strlen(toml)) == CCB_OK);
      free(toml);
      ccb_diag_list diags;
      ccb_diag_list_init(&diags);
      ccb_config *c = NULL;
      CHECK(ccb_config_load(B("cmk/ccb.toml"), NULL, &c, &diags) == CCB_OK);
      CHECK(diags.count == 0);
      CHECK(c != NULL);
      CHECK(c->has_cmake == 1);
      CHECK_STR_EQ(c->cmake_lists, B("cmk/cpp/CMakeLists.txt"));
      CHECK(c->cmake_args_count == 1);
      CHECK_STR_EQ(c->cmake_args[0], "-DFOO=1");
      CHECK(c->java_extra_dirs_count == 1);
      CHECK_STR_EQ(c->java_extra_dirs[0], B("cmk/vendor"));
      ccb_config_free(c);
      ccb_diag_list_free(&diags);
    }
  }

  // Dead config verdicts (Step 7): shrink_resources = true is a
  // load error (no task reads it, so true would silently promise
  // shrinking that never happens); false stays accepted. [paths]
  // libs is removed entirely, so it fails as an unknown key.
  {
    const char *shrink =
      "ccb_version = 1\n"
      "[project]\n"
      "name = \"x\"\n"
      "package = \"com.x\"\n"
      "version = \"1.0\"\n"
      "min_sdk = 26\n"
      "target_sdk = 35\n"
      "compile_sdk = 35\n"
      "[paths]\n"
      "manifest = \"src/main/AndroidManifest.xml\"\n"
      "[build]\n"
      "shrink_resources = true\n";
    CHECK(ccb_mkdir_p(B("shrink/src/main")) == CCB_OK);
    CHECK(ccb_write_file(B("shrink/src/main/AndroidManifest.xml"), "<manifest/>", 11) == CCB_OK);
    CHECK(ccb_write_file(B("shrink/ccb.toml"), shrink, strlen(shrink)) == CCB_OK);
    ccb_diag_list diags;
    ccb_diag_list_init(&diags);
    ccb_config *c = NULL;
    CHECK(ccb_config_load(B("shrink/ccb.toml"), NULL, &c, &diags) == CCB_ERR_CONFIG);
    CHECK(c == NULL);
    CHECK(has_code(&diags, "CCB-E1005"));
    ccb_diag_list_free(&diags);
    const char *libs =
      "ccb_version = 1\n"
      "[project]\n"
      "name = \"x\"\n"
      "package = \"com.x\"\n"
      "version = \"1.0\"\n"
      "min_sdk = 26\n"
      "target_sdk = 35\n"
      "compile_sdk = 35\n"
      "[paths]\n"
      "manifest = \"src/main/AndroidManifest.xml\"\n"
      "libs = \"app/libs\"\n";
    CHECK(ccb_write_file(B("shrink/libs.toml"), libs, strlen(libs)) == CCB_OK);
    ccb_diag_list_init(&diags);
    CHECK(ccb_config_load(B("shrink/libs.toml"), NULL, &c, &diags) == CCB_ERR_CONFIG);
    CHECK(c == NULL);
    CHECK(has_code(&diags, "CCB-E1001"));
    ccb_diag_list_free(&diags);
  }

  ccb_remove_recursive(base);
  TEST_MAIN_END();
}
