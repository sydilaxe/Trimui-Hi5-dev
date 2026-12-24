/* HI5's update on its own, for tools/update_test.sh: checks GitHub (or HI5_UPDATE_API) and installs into a folder.
 *
 *   build/hi5_update APP_DIR [--force] */
#include "update.h"

int main(int argc, char **argv)
{
    update_setup(&hi5_release);
    return update_main(argc, argv);
}
