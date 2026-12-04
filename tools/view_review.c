#include "report_html.h"
int main(int argc, char **argv) {
    if (argc != 2 && argc != 3) {
        fputs("Usage: jovovich-view REPORT.json [PR.json] > review.html\n", stderr);
        return 2;
    }
    return jov_report_html_file(stdout, argv[1], argc == 3 ? argv[2] : NULL);
}
