#ifndef CMD_UPDATE_H
#define CMD_UPDATE_H

/**
 * Update command for fun CLI
 * Usage: fun update
 * Re-downloads and vendors the latest fundamental release
 */

/**
 * Execute the update command
 * @param argc Argument count
 * @param argv Argument vector
 * @return Exit code (0 for success, non-zero for error)
 */
int cmd_update_execute(int argc, const char **argv);

#endif // CMD_UPDATE_H