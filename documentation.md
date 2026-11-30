# Part 1

## Thales

A primeira vez que fiz, comecei usando mutex. Após reler o enunciado, fiz uma busca exploratória acerca de RWLOCKS e então optei por utilizá-los. Para seguir a premissa do enunciado também de evitar declarar variáveis globais, declarei-o no escopo da struct db, no header. Depois, em sequência:

### em db_init:

1. Aloquei dinamicamente memória para o array de RWLOCKS (um rwlock para cada partição);
2. Inicializei os RWLOCKS.

### em db_finalize:

1. Destruí todos os RWLOCKS;
2. Liberei a memória alocada.

### nos métodos read:

1. Detectei a partição;
2. Usei o método rdlock - ele tranca apenas para leitura

- Isso é o principal fator que torna o RWLOCK melhor do que Mutex

### nos métodos write:

1. Detecto as duas partições;
2. Tranco as partições
3. Primeira observação: Para evitar Deadlock, tranco a partição de menor valor primeiro:
   - Isso evita o caso em que uma thread tranca uma, outra tranca outra e nenhuma das duas consegue finalizar sua operação
4. Segunda observação: Para evitar Deadlock, tranco a segunda partição apenas se ela for diferente da primeira:
   - Isso evita o caso em que se tenta trancar uma partição que já estava trancada, o que prenderia infinitamente o programa aqui, já que para ela ser destrancada, teria que necessariamente sair daqui.
5. No método de desbloqueio, destranco a partição de menor valor primeiro e só destranco a segunda se ela foi trancada anteriormente.

# Part 3

## Thales

Para essa parte, o ideal é novamente usar RWLOCK para não trancar o banco inteiro ao fazer snapshots (além de não trancar para cada operação) - operações de leitura devem continuar sendo permitidas.

1. Declarar no header, na struct db "pthread_rwlock_t snaplock;";
2. Adicionar inicialização e destruição em db_init e db_finalize;
3. Implementar wrlock em db_snapshot_begin(...) para inibir novas solicitações de escritas durante o snapshot - age como um mutex trancando todo mundo, mas com a vantagem de que quando liberado, várias ações voltam ao mesmo tempo, e não só uma por vez como no mutex;
4. Implementar rdlock em db_acquire_pair(...) para servir como semáforo para o wrlock: ele vai "suspender" temporariamente a operação até que o wrlock seja liberado. O wrlock depende completamente dele pra funcionar, senão, seria apenas algo bloqueando nada.
5. Liberar os wrlock e rdlock nos respectivos métodos.

### Por que essa primeira abordagem não deu certo na prática
Ao integrar com o WAL (Partes 2 e 4) e rodar os testes sob carga contínua (`./program` e `./program -c 32 -n 1000 -a 16 -s 2 -b 16 -f 2 -p 25`), o `pthread_rwlock_t` padrão da `glibc` dá preferência a leitores (`rdlock`). Como há sempre várias threads clientes fazendo transferências (`rdlock` no `snaplock`), a thread de snapshot (`wrlock`) sofre **starvation**, chegando a esperar **4,5 segundos** (`Maximum wait: 4501.12 ms`) e tirando apenas 7 snapshots durante toda a execução.

### Nova abordagem adotada: Mutex + Semáforo (`catraca` + *lightswitch*)
Para eliminar o starvation mantendo o paralelismo entre partições (Parte 1) e usando apenas primitivas vistas em aula (`pthread_mutex_t` e `sem_t`):
1. Declarar na `struct db`: `catraca` (`pthread_mutex_t`), `mutex_transf` (`pthread_mutex_t`), `sem_transf` (`sem_t`, inicializado em `1`) e `transf_ativas` (`unsigned int`).
2. Em `db_acquire_pair`: a thread passa pela `catraca` (`lock`/`unlock`) segurando `mutex_transf` para incrementar `transf_ativas`; se for a primeira transferência ativa (`transf_ativas == 1`), faz `sem_wait(&self->sem_transf)`. Depois libera os dois mutexes e adquire os `rwlocks` das partições em paralelo.
3. Em `db_release_pair`: após liberar os `rwlocks` das partições, decrementa `transf_ativas` sob `mutex_transf`; se for a última transferência ativa (`transf_ativas == 0`), faz `sem_post(&self->sem_transf)`.
4. Em `db_snapshot_begin`: trava `catraca` (impedindo novas transferências de entrar) e faz `sem_wait(&self->sem_transf)` para aguardar apenas as transferências já em andamento terminarem.
5. Em `db_snapshot_end`: faz `sem_post(&self->sem_transf)` e destrava `catraca`, liberando as transferências pendentes.
