// workspace/config: the one setting workspace/git.c reads. (Rev keeps its settings in src/app.)
#ifndef REV_WORKSPACE_CONFIG_H
#define REV_WORKSPACE_CONFIG_H
typedef enum GitPull { GIT_PULL_FF_ONLY, GIT_PULL_REBASE, GIT_PULL_MERGE } GitPull;
#endif
