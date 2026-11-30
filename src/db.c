/*
 * db.c - O banco: consultas, transferências e snapshots.
 *
 * Implemente as funções de sincronização (db_acquire_*, db_release_*,
 * db_snapshot_begin/end). As operações db_get, db_transfer e db_snapshot, no
 * final do arquivo, já estão prontas e NÃO devem ser alteradas.
 *
 * VOCÊ DEVE ALTERAR ESTE ARQUIVO.
 */

#include <stdlib.h>
#include "db.h"

void db_init(db_t *self, wal_t *wal)
{
    /* Cria as contas (NÃO ALTERE!). */
    char key[KEY_LEN];
    self->wal = wal;
    table_init(&self->table, config.accounts);
    for (unsigned int i = 0; i < config.accounts; i++) {
        account_key(i, key);
        table_insert(&self->table, key, INITIAL_BALANCE);
    }

    self->partition_locks = calloc(config.partitions, sizeof(pthread_rwlock_t));
    if (self->partition_locks == NULL)
        exit(1);
    for (unsigned int i = 0; i < config.partitions; i++)
        pthread_rwlock_init(&self->partition_locks[i], NULL);

    pthread_mutex_init(&self->snapshot_mutex, NULL);
    pthread_cond_init(&self->snapshot_cond, NULL);
    self->active_transfers = 0;
    self->snapshot_active = 0;
    self->snapshot_waiting = 0;

    plog("[db] Initialized\n");
}

void db_finalize(db_t *self)
{
    for (unsigned int i = 0; i < config.partitions; i++)
        pthread_rwlock_destroy(&self->partition_locks[i]);
    free(self->partition_locks);
    pthread_cond_destroy(&self->snapshot_cond);
    pthread_mutex_destroy(&self->snapshot_mutex);

    table_finalize(&self->table);
    plog("[db] Finalized\n");
}

void db_acquire_read(db_t *self, const char *key)
{
    unsigned int p = db_partition_of(self, key);
    pthread_rwlock_rdlock(&self->partition_locks[p]);
}

void db_release_read(db_t *self, const char *key)
{
    unsigned int p = db_partition_of(self, key);
    pthread_rwlock_unlock(&self->partition_locks[p]);
}

void db_acquire_pair(db_t *self, const char *from, const char *to)
{
    pthread_mutex_lock(&self->snapshot_mutex);
    while (self->snapshot_active || self->snapshot_waiting)
        pthread_cond_wait(&self->snapshot_cond, &self->snapshot_mutex);
    self->active_transfers++;
    pthread_mutex_unlock(&self->snapshot_mutex);

    unsigned int p1 = db_partition_of(self, from);
    unsigned int p2 = db_partition_of(self, to);
    if (p1 == p2) {
        pthread_rwlock_wrlock(&self->partition_locks[p1]);
    } else {
        unsigned int first = p1 < p2 ? p1 : p2;
        unsigned int second = p1 < p2 ? p2 : p1;
        pthread_rwlock_wrlock(&self->partition_locks[first]);
        pthread_rwlock_wrlock(&self->partition_locks[second]);
    }
}

void db_release_pair(db_t *self, const char *from, const char *to)
{
    unsigned int p1 = db_partition_of(self, from);
    unsigned int p2 = db_partition_of(self, to);
    if (p1 == p2) {
        pthread_rwlock_unlock(&self->partition_locks[p1]);
    } else {
        unsigned int first = p1 < p2 ? p1 : p2;
        unsigned int second = p1 < p2 ? p2 : p1;
        pthread_rwlock_unlock(&self->partition_locks[second]);
        pthread_rwlock_unlock(&self->partition_locks[first]);
    }

    pthread_mutex_lock(&self->snapshot_mutex);
    self->active_transfers--;
    if (self->active_transfers == 0)
        pthread_cond_broadcast(&self->snapshot_cond);
    pthread_mutex_unlock(&self->snapshot_mutex);
}

void db_snapshot_begin(db_t *self)
{
    pthread_mutex_lock(&self->snapshot_mutex);
    self->snapshot_waiting++;
    while (self->active_transfers != 0 || self->snapshot_active)
        pthread_cond_wait(&self->snapshot_cond, &self->snapshot_mutex);
    self->snapshot_waiting--;
    self->snapshot_active = 1;
    pthread_mutex_unlock(&self->snapshot_mutex);
}

void db_snapshot_end(db_t *self)
{
    pthread_mutex_lock(&self->snapshot_mutex);
    self->snapshot_active = 0;
    pthread_cond_broadcast(&self->snapshot_cond);
    pthread_mutex_unlock(&self->snapshot_mutex);
}

/* --------------------------------------------------------- */
/* ATENÇÃO: Não será necessário modificar as funções abaixo! */
/* --------------------------------------------------------- */

unsigned int db_partition_of(db_t *self, const char *key)
{
    return table_hash(key) % config.partitions;
}

int db_get(db_t *self, const char *key)
{
    db_acquire_read(self, key);
    int balance = table_get(&self->table, key);
    db_release_read(self, key);
    return balance;
}

long db_transfer(db_t *self, const char *from, const char *to, int amount)
{
    long lsn = -1;

    /* Trava as duas contas e, se houver saldo, transfere e registra no log. */
    db_acquire_pair(self, from, to);
    if (table_get(&self->table, from) >= amount) {
        table_add(&self->table, from, -amount);
        table_add(&self->table, to, amount);
        lsn = wal_append(self->wal, from, to, amount);
    }
    db_release_pair(self, from, to);

    /* Só confirma ao cliente depois que o registro estiver em disco. */
    if (lsn >= 0)
        wal_wait_durable(self->wal, lsn);

    return lsn;
}

double db_snapshot(db_t *self, int *balances)
{
    double start = now_ms();
    db_snapshot_begin(self);
    double waited = now_ms() - start;

    for (unsigned int i = 0; i < table_size(&self->table); i++)
        balances[i] = table_value_at(&self->table, i);

    db_snapshot_end(self);
    return waited;
}
