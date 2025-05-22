// TODO: server code that manages the document and handles client instructions

#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>     // for open(), O_RDONLY, O_WRONLY
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <signal.h>
#include <string.h>
#include <pthread.h>
#include <errno.h> 
#include "markdown.h"      
#include "../libs/document.h" 
#include <inttypes.h> 

void *client_thread(void *arg);

static document *doc;
static long interval;

void *client_thread(void *arg) {
    pid_t client_pid = *((pid_t *)arg);
    free(arg);
    fflush(stdout);
    char fifo_c2s[32], fifo_s2c[32];

    // 1) Build the FIFO names
    snprintf(fifo_c2s, sizeof fifo_c2s, "FIFO_C2S_%d", client_pid);
    snprintf(fifo_s2c, sizeof fifo_s2c, "FIFO_S2C_%d", client_pid);

    // 2) If they already exist, unlink (remove) them first
    if (access(fifo_c2s, F_OK) == 0) {
        unlink(fifo_c2s);
    }
    if (access(fifo_s2c, F_OK) == 0) {
        unlink(fifo_s2c);
    }

    // 3) Create them anew with mode 0666 (rw for everyone)
    if (mkfifo(fifo_c2s, 0666) < 0) {
        perror("mkfifo FIFO_C2S");
        pthread_exit(NULL);
    }
    if (mkfifo(fifo_s2c, 0666) < 0) {
        perror("mkfifo FIFO_S2C");
        // clean up the first one before exiting
        unlink(fifo_c2s);
        pthread_exit(NULL);
    }

    kill(client_pid, SIGRTMIN+1);

    // Open the C2S FIFO for reading commands from the client
    int fd_c2s = open(fifo_c2s, O_RDONLY);
    if (fd_c2s < 0) { 
        perror("open C2S"); // cleanup & exit thread
        pthread_exit(NULL);
    }

    // Open the S2C FIFO for writing updates back to the client
    int fd_s2c = open(fifo_s2c, O_WRONLY);
    if (fd_s2c < 0) { 
        perror("open S2C"); 
        close(fd_c2s); // cleanup & exit 
        pthread_exit(NULL);
    }

    
    // TODO: 1) Read username from fd_c2s

    char username[64];
    ssize_t n = read(fd_c2s, username, sizeof(username) - 1);
    if (n > 0) {
        username[n] = '\0';
        fflush(stdout);
    }  
    if (n <= 0) {
        perror("read role");
        close(fd_c2s);
        close(fd_s2c);
        pthread_exit(NULL);
    }



    // 2) Send role/version/document snapshot on fd_s2c
    // Open and search roles.txt
    FILE *roles = fopen("roles.txt", "r");
    char *found_role = NULL;
    if (roles) {
        char line[256];
        while (fgets(line, sizeof(line), roles)) {
            char *saveptr;
            char *user = strtok_r(line, " ", &saveptr); 
            char *role = strtok_r(NULL, " \n", &saveptr); // next token
            if (user && role && strcmp(user, username) == 0) { 
                found_role = strdup(role);
                break;
            }
        }
        fclose(roles);
    } 
    else {
        perror("fopen roles.txt");
    }

    if (found_role) {
        dprintf(fd_s2c, "%s\n", found_role); //send role
        // Send document version and contents
        //pthread_mutex_lock(&doc->lock);
        dprintf(fd_s2c, "%" PRIu64 "\n", doc->current_version);
        dprintf(fd_s2c, "%" PRIu64 "\n", (uint64_t)doc->total_len);
        FILE *out = fdopen(fd_s2c, "w");
        markdown_print(doc, out);
        fflush(out);
        fclose(out);
        //pthread_mutex_unlock(&doc->lock);
        
        free(found_role); 

        // 3) Loop reading commands from fd_c2s,
        // applying them to the document,
        // then return to waiting for more.
        while (true) {
            break;
        }

    }
    //handle rejecting 
    else {
        dprintf(fd_s2c, "Reject UNAUTHORISED\n");
        fflush(stdout);
        sleep(1);
        close(fd_c2s);
        close(fd_s2c);
        unlink(fifo_c2s);
        unlink(fifo_s2c);
        return NULL;
    }

    if (kill(client_pid, SIGRTMIN+1) != 0) {
        perror("kill");
    }

  

    // When client disconnects or on error:
    close(fd_c2s);
    close(fd_s2c);
    unlink(fifo_c2s);
    unlink(fifo_s2c);
    return NULL;
}

void client_connect(pid_t client_pid) {
    pthread_t ptd;
    pid_t *arg = malloc(sizeof(pid_t)); 
    *arg = client_pid;
    if (pthread_create(&ptd, NULL, client_thread, arg) != 0) { 
        perror("pthread_create");
        free(arg); 
        return;
    }
    pthread_detach(ptd); //ensures resource are reclaimed
}

// -----------------------------------------------------------------------------
// Thread that runs every interval and broadcasts a new version.
// You’ll need to implement markdown_increment_version() and your broadcast.
// -----------------------------------------------------------------------------
static void *broadcaster(void *arg) {
    long ms = (long)(uintptr_t)arg;
    while (true) {
        struct timespec ts = {
            .tv_sec  = ms / 1000,
            .tv_nsec = (ms % 1000) * 1000000L
        };
        nanosleep(&ts, NULL);
        // printf("version incremented\n");
        markdown_increment_version(doc);
        // NEED TO serialize and write EDIT/VERSION/END to all clients
    }
    return NULL;
}


int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "Usage: %s <time-interval>\n", argv[0]);
        return EXIT_FAILURE;
    }
    interval = atoi(argv[1]);
    if (interval <= 0) {
        fprintf(stderr, "Invalid interval: %s\n", argv[1]);
        return EXIT_FAILURE;
    }

    // 1) init document
    doc = markdown_init();
    if (!doc) {
        perror("markdown_init");
        return EXIT_FAILURE;
    }

    // 2) announce our PID so clients can signal it
    printf("Server PID: %d\n", getpid());
    fflush(stdout);  // ensure the client sees this immediately

    // 3) block SIGRTMIN & SIGRTMIN+1 in all threads by default
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGRTMIN);
    if (sigprocmask(SIG_BLOCK, &mask, NULL) != 0) {//holds signal rather than interuppting thread, queues
        perror("sigprocmask");
        return 1;
    }

    // // 4) install a handler for SIGRTMIN to catch new-client requests
    // struct sigaction sa = {
    //     .sa_flags   = SA_SIGINFO,
    //     .sa_sigaction = client_connect
    // };
    // sigemptyset(&sa.sa_mask);
    // sigaction(SIGRTMIN, &sa, NULL);

    // 4) spawn the periodic broadcaster thread
    pthread_t bth;
    if (pthread_create(&bth, NULL, broadcaster, (void *)(uintptr_t)interval) != 0) {
        perror("pthread_create");
        return EXIT_FAILURE;
    }

    // 5) the main thread does nothing but wait for signals
    while (true) {
        siginfo_t si;
        if (sigwaitinfo(&mask, &si) == -1) {
            perror("sigwaitinfo");
            continue;
        }
        client_connect(si.si_pid); 
        break;
    }

    // shouldn't be reachable
    return EXIT_SUCCESS;
}
