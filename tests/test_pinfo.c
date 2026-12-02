#define _POSIX_C_SOURCE 200809L
#include "cmd.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <unistd.h>

int pinfo_run(int argc, char **argv, const Theme *theme);

static void test_detection(void)
{
    if (g_test_subprocess()) {
        char *root = g_dir_make_tmp("nieves-pinfo-XXXXXX", NULL);
        char *front = g_build_filename(root, "front", NULL);
        char *manifest = g_build_filename(front, "package.json", NULL);
        char *config = g_build_filename(root, "config", NULL);
        char *arguments[] = {"pinfo", "--json", "--depth", "1", root, NULL};
        g_assert_cmpint(g_mkdir_with_parents(front, 0700), ==, 0);
        g_assert_true(g_file_set_contents(manifest, "{}", -1, NULL));
        g_setenv("XDG_CONFIG_HOME", config, TRUE);
        g_assert_cmpint(pinfo_run(5, arguments, NULL), ==, 0);
        g_remove(manifest); g_rmdir(front); g_rmdir(root);
        g_free(config); g_free(manifest); g_free(front); g_free(root);
        return;
    }
    g_test_trap_subprocess(NULL, 0, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stdout("*\"id\":\"node\"*\"evidence\":\"front/package.json\"*");
    g_test_trap_assert_stdout("*\"verification\":\"not_implemented\"*");
}

static void test_text_report(void)
{
    if (g_test_subprocess()) {
        g_autofree char *root = g_dir_make_tmp("nieves-report-XXXXXX", NULL);
        g_autofree char *env = g_build_filename(root, ".devcontainer", NULL);
        g_autofree char *compose = g_build_filename(env, "docker-compose.yml", NULL);
        g_autofree char *node = g_build_filename(root, "package.json", NULL);
        char *arguments[] = {"pinfo", "-v", root, NULL};
        g_setenv("XDG_CONFIG_HOME", root, TRUE);
        g_assert_cmpint(g_mkdir(env, 0700), ==, 0);
        g_assert_true(g_file_set_contents(node, "{\"engines\":{\"node\":\">=20\"}}", -1, NULL));
        g_assert_true(g_file_set_contents(compose, "services: {}", -1, NULL));
        g_assert_cmpint(pinfo_run(3, arguments, NULL), ==, 0);
        g_remove(compose); g_remove(node); g_rmdir(env); g_rmdir(root);
        return;
    }
    g_test_trap_subprocess(NULL, 0, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stdout("*PROJECT INFO*nieves-report-*ROOT*./*STACK DECLARADO*Node.js*>=20*DECLARED*package.json:1*ENTORNO DE DESARROLLO*.devcontainer*Docker Compose*DECLARED*.devcontainer/docker-compose.yml*VALIDACIONES*PENDING*REPORT END*");
    g_test_trap_assert_stdout_unmatched("*PROJECT INFO*PROJECT INFO*");
    g_test_trap_assert_stdout_unmatched("*BUILD TOOLS*");
    g_test_trap_assert_stdout_unmatched("*\033[*");
}

static void test_text_grouping(void)
{
    if (g_test_subprocess()) {
        g_autofree char *root = g_dir_make_tmp("nieves-report-groups-XXXXXX", NULL);
        g_autofree char *node = g_build_filename(root, "package.json", NULL);
        g_autofree char *pom = g_build_filename(root, "pom.xml", NULL);
        g_autofree char *wrapper_dir = g_build_filename(root, ".mvn", "wrapper", NULL);
        g_autofree char *wrapper = g_build_filename(wrapper_dir, "maven-wrapper.properties", NULL);
        g_autofree char *devcontainer = g_build_filename(root, ".devcontainer", NULL);
        g_autofree char *dockerfile = g_build_filename(devcontainer, "Dockerfile", NULL);
        char *arguments[] = {"pinfo", root, NULL};
        g_setenv("XDG_CONFIG_HOME", root, TRUE);
        g_assert_cmpint(g_mkdir_with_parents(wrapper_dir, 0700), ==, 0);
        g_assert_cmpint(g_mkdir(devcontainer, 0700), ==, 0);
        g_assert_true(g_file_set_contents(node, "{\"engines\":{\"node\":\">=20\"},\"dependencies\":{\"react\":\"19\"}}", -1, NULL));
        g_assert_true(g_file_set_contents(pom, "<project><properties><maven.version>3.9.4</maven.version><java.version>17</java.version></properties></project>", -1, NULL));
        g_assert_true(g_file_set_contents(wrapper, "distributionUrl=https://example.com/apache-maven-3.9.8-bin.zip\n", -1, NULL));
        g_assert_true(g_file_set_contents(dockerfile, "ARG MAVEN_VERSION=3.8.8\n", -1, NULL));
        g_assert_cmpint(pinfo_run(2, arguments, NULL), ==, 0);
        g_remove(dockerfile); g_rmdir(devcontainer); g_remove(wrapper); g_rmdir(wrapper_dir);
        { g_autofree char *parent = g_build_filename(root, ".mvn", NULL); g_rmdir(parent); }
        g_remove(pom); g_remove(node); g_rmdir(root);
        return;
    }
    g_test_trap_subprocess(NULL, 0, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stdout("*FRONTEND*React*19*DECLARED*RUNTIME*Node.js*>=20*DECLARED*BUILD TOOLS*Maven declarado*3.9.4*DECLARED*Maven predeterminado*3.8.8*DEFAULT*Maven Wrapper*3.9.8*WRAPPER*");
    g_test_trap_assert_stdout_unmatched("*FRONTEND*Node.js*RUNTIME*");
}

static void test_text_consolidation(void)
{
    if (g_test_subprocess()) {
        g_autofree char *root = g_dir_make_tmp("nieves-report-duplicates-XXXXXX", NULL);
        g_autofree char *project = g_build_filename(root, "pyproject.toml", NULL);
        g_autofree char *requirements = g_build_filename(root, "requirements.txt", NULL);
        char *arguments[] = {"pinfo", "-v", root, NULL};
        g_setenv("XDG_CONFIG_HOME", root, TRUE);
        g_assert_true(g_file_set_contents(project, "[project]\nname = 'example'\n", -1, NULL));
        g_assert_true(g_file_set_contents(requirements, "example\n", -1, NULL));
        g_assert_cmpint(pinfo_run(3, arguments, NULL), ==, 0);
        g_remove(project); g_remove(requirements); g_rmdir(root);
        return;
    }
    g_test_trap_subprocess(NULL, 0, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stdout("*RUNTIME*Python*pyproject.toml:1*requirements.txt:1*");
    g_test_trap_assert_stdout_unmatched("*Python*Python*");
}

static void test_text_distinct_versions(void)
{
    if (g_test_subprocess()) {
        g_autofree char *root = g_dir_make_tmp("nieves-report-versions-XXXXXX", NULL);
        g_autofree char *manifest = g_build_filename(root, "versions.json", NULL);
        g_autofree char *config = g_build_filename(root, "config", NULL);
        g_autofree char *rules = g_build_filename(config, "nieves-terminal", "pinfo", NULL);
        g_autofree char *first = g_build_filename(rules, "first.ini", NULL);
        g_autofree char *second = g_build_filename(rules, "second.ini", NULL);
        char *arguments[] = {"pinfo", root, NULL};
        g_setenv("XDG_CONFIG_HOME", config, TRUE);
        g_assert_cmpint(g_mkdir_with_parents(rules, 0700), ==, 0);
        g_assert_true(g_file_set_contents(manifest, "{\"first\":\"1.0\",\"second\":\"2.0\"}", -1, NULL));
        g_assert_true(g_file_set_contents(first, "[rule]\nid=first\nname=Widget\ndetect=versions.json\njson_version=first\n", -1, NULL));
        g_assert_true(g_file_set_contents(second, "[rule]\nid=second\nname=Widget\ndetect=versions.json\njson_version=second\n", -1, NULL));
        g_assert_cmpint(pinfo_run(2, arguments, NULL), ==, 0);
        g_remove(first); g_remove(second); g_rmdir(rules);
        { g_autofree char *parent = g_build_filename(config, "nieves-terminal", NULL); g_rmdir(parent); }
        g_rmdir(config); g_remove(manifest); g_rmdir(root);
        return;
    }
    g_test_trap_subprocess(NULL, 0, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stdout("*Widget*1.0*Widget*2.0*");
}

static void test_depth_and_override(void)
{
    if (g_test_subprocess()) {
        char *root = g_dir_make_tmp("nieves-pinfo-override-XXXXXX", NULL);
        char *front = g_build_filename(root, "front", NULL);
        char *manifest = g_build_filename(front, "custom.json", NULL);
        char *config = g_build_filename(root, "config", NULL);
        char *rules = g_build_filename(config, "nieves-terminal", "pinfo", NULL);
        char *rule = g_build_filename(rules, "override.ini", NULL);
        char *shallow[] = {"pinfo", "--json", "--depth", "0", root, NULL};
        char *deep[] = {"pinfo", "--json", root, NULL};
        g_assert_cmpint(g_mkdir_with_parents(front, 0700), ==, 0);
        g_assert_cmpint(g_mkdir_with_parents(rules, 0700), ==, 0);
        g_assert_true(g_file_set_contents(manifest, "{}", -1, NULL));
        g_assert_true(g_file_set_contents(rule, "[rule]\nid=node\nname=Custom Node\ndetect=custom.json\n", -1, NULL));
        g_setenv("XDG_CONFIG_HOME", config, TRUE);
        g_assert_cmpint(pinfo_run(5, shallow, NULL), ==, 0);
        g_assert_cmpint(pinfo_run(3, deep, NULL), ==, 0);
        g_remove(rule); g_rmdir(rules);
        {
            char *parent = g_build_filename(config, "nieves-terminal", NULL);
            g_rmdir(parent); g_free(parent);
        }
        g_rmdir(config); g_remove(manifest); g_rmdir(front); g_rmdir(root);
        g_free(rule); g_free(rules); g_free(config); g_free(manifest); g_free(front); g_free(root);
        return;
    }
    g_test_trap_subprocess(NULL, 0, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stdout("*\"detections\":[]*\"id\":\"node\",\"name\":\"Custom Node\",\"evidence\":\"front/custom.json\"*");
}

static void test_invalid_depth(void)
{
    if (g_test_subprocess()) {
        char *arguments[] = {"pinfo", "--json", "--depth", "-1", NULL};
        g_assert_cmpint(pinfo_run(4, arguments, NULL), ==, 2);
        return;
    }
    g_test_trap_subprocess(NULL, 0, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stdout("*\"error\":*\"code\":2*");
}

static void test_invalid_extractor_path(void)
{
    if (g_test_subprocess()) {
        char *root = g_dir_make_tmp("nieves-pinfo-path-XXXXXX", NULL);
        char *rules = g_build_filename(root, "nieves-terminal", "pinfo", NULL);
        char *rule = g_build_filename(rules, "invalid.ini", NULL);
        char *arguments[] = {"pinfo", "-i", "unsafe", NULL};
        g_assert_cmpint(g_mkdir_with_parents(rules, 0700), ==, 0);
        g_setenv("XDG_CONFIG_HOME", root, TRUE);
        g_assert_true(g_file_set_contents(rule, "[rule]\nid=unsafe\nname=Unsafe\ndetect=pom.xml\n[extract]\njava.declared=xml:../pom.xml:/project/properties/java.version\n", -1, NULL));
        g_assert_cmpint(pinfo_run(3, arguments, NULL), ==, 1);
        g_assert_true(g_file_set_contents(rule, "[rule]\nid=unsafe\nname=Unsafe\ndetect=pom.xml\n[extract]\njava.declared=xml:/tmp/pom.xml:/project/properties/java.version\n", -1, NULL));
        g_assert_cmpint(pinfo_run(3, arguments, NULL), ==, 1);
        g_remove(rule); g_rmdir(rules);
        { char *parent = g_build_filename(root, "nieves-terminal", NULL); g_rmdir(parent); g_free(parent); }
        g_rmdir(root); g_free(rule); g_free(rules); g_free(root);
        return;
    }
    g_test_trap_subprocess(NULL, 0, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stderr("*regla inválida*regla no encontrada*regla inválida*");
}

static void test_framework_dependencies(void)
{
    if (g_test_subprocess()) {
        char *root = g_dir_make_tmp("nieves-pinfo-framework-XXXXXX", NULL);
        char *front = g_build_filename(root, "front", NULL);
        char *webpack = g_build_filename(root, "webpack", NULL);
        char *manifest = g_build_filename(front, "package.json", NULL);
        char *auxiliary = g_build_filename(webpack, "package.json", NULL);
        char *jhipster = g_build_filename(front, ".yo-rc.json", NULL);
        char *other_yeoman = g_build_filename(webpack, ".yo-rc.json", NULL);
        char *config = g_build_filename(root, "config", NULL);
        char *arguments[] = {"pinfo", "--json", root, NULL};
        g_assert_cmpint(g_mkdir_with_parents(front, 0700), ==, 0);
        g_assert_cmpint(g_mkdir_with_parents(webpack, 0700), ==, 0);
        g_assert_true(g_file_set_contents(manifest, "{\"engines\":{\"node\":\">=24.18.0\"},\"dependencies\":{\"react\":\"19.2.7\"},\"devDependencies\":{\"@angular/core\":\"^17.0.0\"}}", -1, NULL));
        g_assert_true(g_file_set_contents(jhipster, "{\"generator-jhipster\":{\"jhipsterVersion\":\"9.2.0\"}}", -1, NULL));
        g_assert_true(g_file_set_contents(other_yeoman, "{\"generator-other\":{}}", -1, NULL));
        g_assert_true(g_file_set_contents(auxiliary, "{\"description\":\"react and @angular/core\"}", -1, NULL));
        g_setenv("XDG_CONFIG_HOME", config, TRUE);
        g_assert_cmpint(pinfo_run(3, arguments, NULL), ==, 0);
        g_remove(other_yeoman); g_remove(jhipster); g_remove(manifest); g_remove(auxiliary); g_rmdir(front); g_rmdir(webpack); g_rmdir(root);
        g_free(config); g_free(other_yeoman); g_free(jhipster); g_free(auxiliary); g_free(manifest); g_free(webpack); g_free(front); g_free(root);
        return;
    }
    g_test_trap_subprocess(NULL, 0, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stdout("*\"id\":\"angular\",\"name\":\"Angular\",\"evidence\":\"front/package.json\",\"declared_version\":\"^17.0.0\"*");
    g_test_trap_assert_stdout("*\"id\":\"react\",\"name\":\"React\",\"evidence\":\"front/package.json\",\"declared_version\":\"19.2.7\"*");
    g_test_trap_assert_stdout("*\"id\":\"node\",\"name\":\"Node.js\",\"evidence\":\"front/package.json\",\"declared_version\":\">=24.18.0\"*");
    g_test_trap_assert_stdout("*\"id\":\"jhipster\",\"name\":\"JHipster\",\"evidence\":\"front/.yo-rc.json\",\"declared_version\":\"9.2.0\"*");
    g_test_trap_assert_stdout_unmatched("*\"id\":\"react\",\"name\":\"React\",\"evidence\":\"webpack/package.json\"*");
    g_test_trap_assert_stdout_unmatched("*\"id\":\"jhipster\",\"name\":\"JHipster\",\"evidence\":\"webpack/.yo-rc.json\"*");
}

static void test_untrusted_rules(void)
{
    if (g_test_subprocess()) {
        char *root = g_dir_make_tmp("nieves-pinfo-trust-XXXXXX", NULL);
        char *project = g_build_filename(root, "project", NULL);
        char *project_rules = g_build_filename(project, "pinfo", NULL);
        char *untrusted = g_build_filename(project_rules, "node.ini", NULL);
        char *manifest = g_build_filename(project, "package.json", NULL);
        char *config = g_build_filename(root, "config", NULL);
        char *rules = g_build_filename(config, "nieves-terminal", "pinfo", NULL);
        char *invalid = g_build_filename(rules, "invalid.ini", NULL);
        char *arguments[] = {"pinfo", "-v", project, NULL};
        g_assert_cmpint(g_mkdir_with_parents(project_rules, 0700), ==, 0);
        g_assert_cmpint(g_mkdir_with_parents(rules, 0700), ==, 0);
        g_assert_true(g_file_set_contents(manifest, "{}", -1, NULL));
        g_assert_true(g_file_set_contents(untrusted, "[rule]\nid=node\nname=UNTRUSTED\ndetect=package.json\n", -1, NULL));
        g_assert_true(g_file_set_contents(invalid, "[rule]\nid=node\n", -1, NULL));
        g_setenv("XDG_CONFIG_HOME", config, TRUE);
        g_assert_cmpint(pinfo_run(3, arguments, NULL), ==, 0);
        g_remove(invalid); g_rmdir(rules);
        {
            char *parent = g_build_filename(config, "nieves-terminal", NULL);
            g_rmdir(parent); g_free(parent);
        }
        g_rmdir(config); g_remove(manifest); g_remove(untrusted); g_rmdir(project_rules); g_rmdir(project); g_rmdir(root);
        g_free(invalid); g_free(rules); g_free(config); g_free(manifest); g_free(untrusted);
        g_free(project_rules); g_free(project); g_free(root);
        return;
    }
    g_test_trap_subprocess(NULL, 0, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stdout("*Node.js*package.json*");
    g_test_trap_assert_stdout_unmatched("*UNTRUSTED*");
    g_test_trap_assert_stderr("*invalid.ini*regla inválida*");
}

static void test_maven_frameworks(void)
{
    if (g_test_subprocess()) {
        char *root = g_dir_make_tmp("nieves-pinfo-maven-XXXXXX", NULL);
        char *boot = g_build_filename(root, "boot", NULL);
        char *plain = g_build_filename(root, "plain", NULL);
        char *property = g_build_filename(root, "property", NULL);
        char *cycle = g_build_filename(root, "cycle", NULL);
        char *boot_pom = g_build_filename(boot, "pom.xml", NULL);
        char *plain_pom = g_build_filename(plain, "pom.xml", NULL);
        char *property_pom = g_build_filename(property, "pom.xml", NULL);
        char *cycle_pom = g_build_filename(cycle, "pom.xml", NULL);
        char *wrapper_dir = g_build_filename(property, ".mvn", "wrapper", NULL);
        char *wrapper = g_build_filename(wrapper_dir, "maven-wrapper.properties", NULL);
        char *plain_maven = g_build_filename(plain, ".mvn", NULL);
        char *property_maven = g_build_filename(property, ".mvn", NULL);
        char *config = g_build_filename(root, "config", NULL);
        char *arguments[] = {"pinfo", "--json", root, NULL};
        g_assert_cmpint(g_mkdir_with_parents(boot, 0700), ==, 0);
        g_assert_cmpint(g_mkdir_with_parents(plain, 0700), ==, 0);
        g_assert_cmpint(g_mkdir_with_parents(property, 0700), ==, 0);
        g_assert_cmpint(g_mkdir_with_parents(cycle, 0700), ==, 0);
        g_assert_cmpint(g_mkdir_with_parents(wrapper_dir, 0700), ==, 0);
        g_assert_true(g_file_set_contents(wrapper, "distributionUrl=https\\://repo.maven.apache.org/maven2/org/apache/maven/apache-maven/3.6.3/apache-maven-3.6.3-bin.zip\n", -1, NULL));
        g_assert_cmpint(symlink(property_maven, plain_maven), ==, 0);
        g_assert_true(g_file_set_contents(boot_pom, "<project><parent><groupId>org.springframework.boot</groupId><artifactId>spring-boot-starter-parent</artifactId><version>4.0.7</version></parent><properties><spring-boot.version>4.1.0</spring-boot.version></properties></project>", -1, NULL));
        g_assert_true(g_file_set_contents(plain_pom, "<project><properties><maven.compiler.source>11</maven.compiler.source><maven.compiler.target>17</maven.compiler.target></properties><!-- org.springframework.boot:spring-boot-starter --><dependencies><dependency><groupId>org.springframework</groupId><artifactId>spring-web</artifactId></dependency></dependencies></project>", -1, NULL));
        g_assert_true(g_file_set_contents(property_pom, "<project><properties><spring-boot.version>2.6.6</spring-boot.version><java.version>11</java.version><maven.compiler.release>${java.version}</maven.compiler.release><maven.version>3.8.5</maven.version></properties><dependencies><dependency><groupId>org.springframework.boot</groupId><artifactId>spring-boot-starter</artifactId><version>${spring-boot.version}</version></dependency></dependencies></project>", -1, NULL));
        g_assert_true(g_file_set_contents(cycle_pom, "<project><properties><first>${second}</first><second>${first}</second><java.version>${first}</java.version></properties><parent><groupId>org.springframework.boot</groupId><artifactId>spring-boot-starter-parent</artifactId><version>${first}</version></parent></project>", -1, NULL));
        g_setenv("XDG_CONFIG_HOME", config, TRUE);
        g_assert_cmpint(pinfo_run(3, arguments, NULL), ==, 0);
        g_remove(plain_maven); g_remove(wrapper); g_rmdir(wrapper_dir);
        { char *parent = g_build_filename(property, ".mvn", NULL); g_rmdir(parent); g_free(parent); }
        g_remove(boot_pom); g_remove(plain_pom); g_remove(property_pom); g_remove(cycle_pom); g_rmdir(boot); g_rmdir(plain); g_rmdir(property); g_rmdir(cycle); g_rmdir(root);
        g_free(plain_maven); g_free(property_maven); g_free(wrapper); g_free(wrapper_dir);
        g_free(config); g_free(cycle_pom); g_free(property_pom); g_free(plain_pom); g_free(boot_pom); g_free(cycle); g_free(property); g_free(plain); g_free(boot); g_free(root);
        return;
    }
    g_test_trap_subprocess(NULL, 0, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stdout("*\"id\":\"spring-boot\",\"name\":\"Spring Boot\",\"evidence\":\"boot/pom.xml\",\"declared_version\":\"4.0.7\"*");
    g_test_trap_assert_stdout_unmatched("*\"id\":\"spring-boot\",\"name\":\"Spring Boot\",\"evidence\":\"plain/pom.xml\"*");
    g_test_trap_assert_stdout("*\"id\":\"spring-boot\",\"name\":\"Spring Boot\",\"evidence\":\"property/pom.xml\",\"declared_version\":\"2.6.6\"*");
    g_test_trap_assert_stdout("*\"name\":\"maven\",\"type\":\"wrapper\",\"value\":\"3.6.3\",\"evidence\":\"property/.mvn/wrapper/maven-wrapper.properties\"*");
    g_test_trap_assert_stdout("*\"name\":\"maven\",\"type\":\"declared\",\"value\":\"3.8.5\",\"evidence\":\"property/pom.xml\"*");
    g_test_trap_assert_stdout("*\"evidence\":\"boot/pom.xml\",\"values\":[]*");
    g_test_trap_assert_stdout("*\"name\":\"java\",\"type\":\"declared\",\"value\":\"11\",\"evidence\":\"plain/pom.xml\"*");
    g_test_trap_assert_stdout("*\"name\":\"java.target\",\"type\":\"declared\",\"value\":\"17\",\"evidence\":\"plain/pom.xml\"*");
    g_test_trap_assert_stdout("*source=11 y target=17 difieren*");
    g_test_trap_assert_stdout("*\"name\":\"java\",\"type\":\"declared\",\"value\":\"${first}\",\"evidence\":\"cycle/pom.xml\"*");
    g_test_trap_assert_stdout_unmatched("*\"evidence\":\"plain/.mvn/wrapper/maven-wrapper.properties\"*");
    g_test_trap_assert_stdout("*versiones declaradas diferentes (4.0.7 y spring-boot.version=4.1.0)*");
    g_test_trap_assert_stdout("*propiedad Maven no resuelta (${first})*");
}

static void test_invalid_manifests(void)
{
    if (g_test_subprocess()) {
        char *root = g_dir_make_tmp("nieves-pinfo-invalid-XXXXXX", NULL);
        char *package = g_build_filename(root, "package.json", NULL);
        char *pom = g_build_filename(root, "pom.xml", NULL);
        char *config = g_build_filename(root, "config", NULL);
        char *arguments[] = {"pinfo", "--json", root, NULL};
        g_assert_true(g_file_set_contents(package, "{invalid", -1, NULL));
        g_assert_true(g_file_set_contents(pom, "<project><parent>", -1, NULL));
        g_setenv("XDG_CONFIG_HOME", config, TRUE);
        g_assert_cmpint(pinfo_run(3, arguments, NULL), ==, 0);
        g_remove(package); g_remove(pom); g_rmdir(root);
        g_free(config); g_free(pom); g_free(package); g_free(root);
        return;
    }
    g_test_trap_subprocess(NULL, 0, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stdout("*\"warnings\":*package.json*pom.xml*");
    g_test_trap_assert_stdout_unmatched("*\"id\":\"react\"*");
    g_test_trap_assert_stdout_unmatched("*\"id\":\"spring-boot\"*");
}

static void test_declarative_maven(void)
{
    if (g_test_subprocess()) {
        const char *pom_text = "<project>\n<properties><minor>6</minor><level>1.${minor}</level><java.version>21</java.version><maven.version>3.8.5</maven.version></properties>\n<build><pluginManagement><plugins><plugin>\n<artifactId>maven-compiler-plugin</artifactId>\n<configuration><source>${level}</source><target>17</target></configuration>\n</plugin></plugins></pluginManagement></build>\n</project>\n";
        char *root = g_dir_make_tmp("nieves-pinfo-declarative-XXXXXX", NULL);
        char *pom = g_build_filename(root, "pom.xml", NULL);
        char *classpath = g_build_filename(root, ".classpath", NULL);
        char *bin = g_build_filename(root, "bin", NULL);
        char *bin_pom = g_build_filename(bin, "pom.xml", NULL);
        char *copy_dir = g_build_filename(root, "copy", NULL);
        char *copy_pom = g_build_filename(copy_dir, "pom.xml", NULL);
        char *out = g_build_filename(root, "out", NULL);
        char *out_pom = g_build_filename(out, "pom.xml", NULL);
        char *container = g_build_filename(root, ".devcontainer", NULL);
        char *dockerfile = g_build_filename(container, "Dockerfile", NULL);
        char *devjson = g_build_filename(container, "devcontainer.json", NULL);
        char *config = g_build_filename(root, "config", NULL);
        char *rules = g_build_filename(config, "nieves-terminal", "pinfo", NULL);
        char *rule = g_build_filename(rules, "java.ini", NULL);
        char *arguments[] = {"pinfo", "--json", "-v", root, NULL};
        char *list[] = {"pinfo", "--json", "-l", NULL};
        g_assert_cmpint(g_mkdir_with_parents(bin, 0700), ==, 0);
        g_assert_cmpint(g_mkdir_with_parents(copy_dir, 0700), ==, 0);
        g_assert_cmpint(g_mkdir_with_parents(out, 0700), ==, 0);
        g_assert_cmpint(g_mkdir_with_parents(container, 0700), ==, 0);
        g_assert_cmpint(g_mkdir_with_parents(rules, 0700), ==, 0);
        g_assert_true(g_file_set_contents(pom, pom_text, -1, NULL));
        g_assert_true(g_file_set_contents(bin_pom, pom_text, -1, NULL));
        g_assert_true(g_file_set_contents(copy_pom, pom_text, -1, NULL));
        g_assert_true(g_file_set_contents(out_pom, "<project><properties><java.version>99</java.version></properties></project>", -1, NULL));
        g_assert_true(g_file_set_contents(classpath, "<classpath><classpathentry kind='output' path='bin'/></classpath>", -1, NULL));
        g_assert_true(g_file_set_contents(dockerfile, "FROM example\nARG MAVEN_VERSION=\"3.8.1\"\n", -1, NULL));
        g_setenv("XDG_CONFIG_HOME", config, TRUE);
        g_assert_cmpint(pinfo_run(4, arguments, NULL), ==, 0);
        g_assert_true(g_file_set_contents(devjson, "// For format details: https://example.test\n{\n\"other\": {\"url\":\"https://example.test/*path*/\\\"//part\", \"MAVEN_VERSION\": \"0\"},\n\"build\": {\"args\": {\n/* comment */ \"MAVEN_VERSION\":\n\"3.9.9\",\n},},}\n", -1, NULL));
        g_assert_cmpint(pinfo_run(4, arguments, NULL), ==, 0);
        g_assert_true(g_file_set_contents(devjson, "{\"build\":{\"args\":{\"MAVEN_VERSION\":\"\"}}}", -1, NULL));
        g_assert_cmpint(pinfo_run(4, arguments, NULL), ==, 0);
        g_assert_true(g_file_set_contents(devjson, "{ /* unclosed", -1, NULL));
        g_assert_cmpint(pinfo_run(4, arguments, NULL), ==, 0);
        g_assert_true(g_file_set_contents(devjson, "{}\0garbage", 10, NULL));
        g_assert_cmpint(pinfo_run(4, arguments, NULL), ==, 0);
        g_assert_true(g_file_set_contents(pom, "<project><properties><java.version>21</java.version></properties><build><plugins><plugin><artifactId>maven-compiler-plugin</artifactId><configuration><release>17</release><source>1.6</source><target>17</target></configuration></plugin></plugins></build></project>", -1, NULL));
        g_assert_cmpint(pinfo_run(4, arguments, NULL), ==, 0);
        g_assert_true(g_file_set_contents(rule, "[rule]\nid=java-maven\nname=Custom Java\ndetect=pom.xml\n[extract]\njava.declared=xml:pom.xml:/project/properties/java.version | xml:pom.xml:/project/build//plugin[artifactId='maven-compiler-plugin']/configuration/release\n", -1, NULL));
        g_assert_cmpint(pinfo_run(4, arguments, NULL), ==, 0);
        g_assert_cmpint(pinfo_run(3, list, NULL), ==, 0);
        g_remove(rule); g_rmdir(rules);
        { char *parent = g_build_filename(config, "nieves-terminal", NULL); g_rmdir(parent); g_free(parent); }
        g_rmdir(config); g_remove(devjson); g_remove(dockerfile); g_rmdir(container);
        g_remove(bin_pom); g_rmdir(bin); g_remove(copy_pom); g_rmdir(copy_dir);
        g_remove(out_pom); g_rmdir(out); g_remove(classpath); g_remove(pom); g_rmdir(root);
        g_free(rule); g_free(rules); g_free(config); g_free(devjson); g_free(dockerfile); g_free(container);
        g_free(out_pom); g_free(out); g_free(copy_pom); g_free(copy_dir); g_free(bin_pom); g_free(bin);
        g_free(classpath); g_free(pom); g_free(root);
        return;
    }
    g_test_trap_subprocess(NULL, 0, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stdout("*\"identical_copies\":[\"bin/pom.xml\",\"copy/pom.xml\"]*");
    g_test_trap_assert_stdout("*\"projects\":[{\"root\":\".\",\"detection_indexes\":[0]}]*");
    g_test_trap_assert_stdout("*\"name\":\"java\",\"type\":\"declared\",\"value\":\"1.6\",\"evidence\":\"pom.xml\",\"line\":5*\"jdk_range\":\"8..11\"*");
    g_test_trap_assert_stdout("*\"name\":\"java.target\",\"type\":\"declared\",\"value\":\"17\"*source=1.6 y target=17 difieren*");
    g_test_trap_assert_stdout("*\"name\":\"maven\",\"type\":\"default\",\"value\":\"3.8.1\",\"evidence\":\".devcontainer/Dockerfile\",\"line\":2*");
    g_test_trap_assert_stdout("*\"name\":\"maven\",\"type\":\"default\",\"value\":\"3.9.9\",\"evidence\":\".devcontainer/devcontainer.json\",\"line\":6*");
    g_test_trap_assert_stdout("*\"name\":\"maven\",\"type\":\"default\",\"value\":\"\",\"evidence\":\".devcontainer/devcontainer.json\"*");
    g_test_trap_assert_stdout("*comentario JSON sin cerrar*");
    g_test_trap_assert_stdout("*\"name\":\"java\",\"type\":\"declared\",\"value\":\"17\",\"evidence\":\"pom.xml\"*");
    g_test_trap_assert_stdout("*\"name\":\"Custom Java\",\"evidence\":\"pom.xml\",\"values\":[{\"name\":\"java\",\"type\":\"declared\",\"value\":\"21\"*");
    g_test_trap_assert_stdout("*\"id\":\"java-maven\",\"name\":\"Custom Java\",\"origin\":\"user\"*");
    g_test_trap_assert_stdout_unmatched("*\"value\":\"99\"*");
}

static void test_custom_extractors(void)
{
    if (g_test_subprocess()) {
        char *root = g_dir_make_tmp("nieves-pinfo-extract-XXXXXX", NULL);
        char *project = g_build_filename(root, "project", NULL);
        char *pom = g_build_filename(project, "pom.xml", NULL);
        char *props = g_build_filename(project, "version.properties", NULL);
        char *text = g_build_filename(project, "version.txt", NULL);
        char *outside = g_build_filename(root, "outside", NULL);
        char *secret = g_build_filename(outside, "secret.txt", NULL);
        char *link = g_build_filename(project, "link", NULL);
        char *config = g_build_filename(root, "config", NULL);
        char *rules = g_build_filename(config, "nieves-terminal", "pinfo", NULL);
        char *rule = g_build_filename(rules, "probe.ini", NULL);
        char *arguments[] = {"pinfo", "--json", project, NULL};
        g_assert_cmpint(g_mkdir_with_parents(project, 0700), ==, 0);
        g_assert_cmpint(g_mkdir_with_parents(outside, 0700), ==, 0);
        g_assert_cmpint(g_mkdir_with_parents(rules, 0700), ==, 0);
        g_assert_true(g_file_set_contents(pom, "<project><wrapper><thing><name>chosen</name><version>4</version></thing></wrapper></project>", -1, NULL));
        g_assert_true(g_file_set_contents(props, "# comment\na\\:b = 2.\\\n  0\n", -1, NULL));
        g_assert_true(g_file_set_contents(text, "nothing\nversion=beta\n", -1, NULL));
        g_assert_true(g_file_set_contents(secret, "SECRET", -1, NULL));
        g_assert_cmpint(symlink(outside, link), ==, 0);
        g_assert_true(g_file_set_contents(rule,
            "[rule]\nid=probe\nname=Probe\ndetect=pom.xml\n[extract]\n"
            "xml.declared=xml:pom.xml:/project//thing[name='chosen']/version\n"
            "props.default=properties:version.properties:a:b\n"
            "text.declared=regex:version.txt:^version=(alpha|beta)$\n"
            "safe.declared=regex:link/secret.txt:(SECRET)\n", -1, NULL));
        g_setenv("XDG_CONFIG_HOME", config, TRUE);
        g_assert_cmpint(pinfo_run(3, arguments, NULL), ==, 0);
        g_remove(rule); g_rmdir(rules);
        { char *parent = g_build_filename(config, "nieves-terminal", NULL); g_rmdir(parent); g_free(parent); }
        g_rmdir(config); g_remove(link); g_remove(secret); g_rmdir(outside);
        g_remove(text); g_remove(props); g_remove(pom); g_rmdir(project); g_rmdir(root);
        g_free(rule); g_free(rules); g_free(config); g_free(link); g_free(secret); g_free(outside);
        g_free(text); g_free(props); g_free(pom); g_free(project); g_free(root);
        return;
    }
    g_test_trap_subprocess(NULL, 0, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stdout("*\"name\":\"xml\",\"type\":\"declared\",\"value\":\"4\"*");
    g_test_trap_assert_stdout("*\"name\":\"props\",\"type\":\"default\",\"value\":\"2.0\",\"evidence\":\"version.properties\",\"line\":2*");
    g_test_trap_assert_stdout("*\"name\":\"text\",\"type\":\"declared\",\"value\":\"beta\",\"evidence\":\"version.txt\",\"line\":2*");
    g_test_trap_assert_stdout_unmatched("*SECRET*");
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/pinfo/detection", test_detection);
    g_test_add_func("/pinfo/text-report", test_text_report);
    g_test_add_func("/pinfo/text-grouping", test_text_grouping);
    g_test_add_func("/pinfo/text-consolidation", test_text_consolidation);
    g_test_add_func("/pinfo/text-distinct-versions", test_text_distinct_versions);
    g_test_add_func("/pinfo/depth-override", test_depth_and_override);
    g_test_add_func("/pinfo/invalid-depth", test_invalid_depth);
    g_test_add_func("/pinfo/invalid-extractor-path", test_invalid_extractor_path);
    g_test_add_func("/pinfo/framework-dependencies", test_framework_dependencies);
    g_test_add_func("/pinfo/maven-frameworks", test_maven_frameworks);
    g_test_add_func("/pinfo/invalid-manifests", test_invalid_manifests);
    g_test_add_func("/pinfo/declarative-maven", test_declarative_maven);
    g_test_add_func("/pinfo/custom-extractors", test_custom_extractors);
    g_test_add_func("/pinfo/untrusted-rules", test_untrusted_rules);
    return g_test_run();
}