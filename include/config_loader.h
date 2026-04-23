/**
 * PCD T31 - API public pentru încărcarea configurației cu libconfig
 */

#ifndef CONFIG_LOADER_H
#define CONFIG_LOADER_H

#include "server.h"
/* pentru tipurile de configurație ale serverului */

/**
 * Încarcă un fișier libconfig .cfg în server_config_t.
 * La eroare de analiză, valorile implicite sunt păstrate și se returnează 0 (nu-i fatal).
 * @return 0 la succes sau eroare benignă (se folosesc valorile implicite), -1 la eroare fatală.
 */
int  config_load(const char*path, server_config_t*out);

/**
 * Eliberează resursele deținute de server_config_t.
 * În prezent este o operație vidă; este prezentă pentru expansiune viitoare.
 */
void config_free(server_config_t*cfg);

#endif /* CONFIG_LOADER_H */