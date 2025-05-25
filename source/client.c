//TODO: client code that can send instructions to server.
#define _XOPEN_SOURCE 700
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <fcntl.h>
#include <string.h>
#include <errno.h>
#include <pthread.h>
#include <sys/types.h>
#include <time.h>
#include <stdint.h>
#include <stdbool.h>
#include "../libs/document.h" 
#include "markdown.h"
#include <inttypes.h>  // for PRIu64

static version_log *head = NULL, *tail = NULL;

static version_log *new_version_bucket(uint64_t version) {
    version_log *v = calloc(1, sizeof *v);
    if (!v) return NULL;
    v->version     = version;
    v->head_entry  = NULL;
    v->next        = NULL;
    if (!head) head = v;
    else         tail->next = v;
    tail = v;
    return v;
}

static void append_edit(version_log *v,
                        const char *user,
                        const char *cmd,
                        bool success,
                        const char *reason) {
    edit_log_entry *e = malloc(sizeof *e);
    e->user    = strdup(user);
    e->command = strdup(cmd);
    e->success = success;
    e->reason  = success ? NULL : strdup(reason);
    e->next    = NULL;

    if (!v->head_entry) v->head_entry = e;
    else {
        edit_log_entry *cur = v->head_entry;
        while (cur->next) cur = cur->next;
        cur->next = e;
    }
}

static void free_logs(void) {
    for (version_log *v = head; v; ) {
        version_log *next_v = v->next;
        for (edit_log_entry *e = v->head_entry; e; ) {
            edit_log_entry *next_e = e->next;
            free(e->user);
            free(e->command);
            free(e->reason);
            free(e);
            e = next_e;
        }
        free(v);
        v = next_v;
    }
    head = tail = NULL;
}

void *input_thread_fn(void *arg);
void *listener_thread_fn(void *arg);

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "Usage: %s <server_pid> <username>\n", argv[0]);
        return EXIT_FAILURE;
    }

    // head = malloc(sizeof(version_log));

    // 1) Parse arguments
    pid_t server_pid = (pid_t)strtol(argv[1], NULL, 10);
    const char *username = argv[2];

    // 2) Block SIGRTMIN+1 and send SIGRTMIN to server
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGRTMIN + 1);
    if (sigprocmask(SIG_BLOCK, &mask, NULL) != 0) {
        perror("sigprocmask");
        return 1;
    }

    if (kill(server_pid, SIGRTMIN) < 0) { // Send SIGRTMIN server
        perror("kill(SIGRTMIN)");
        return EXIT_FAILURE;
    }

    // 3) Wait for server’s SIGRTMIN+1 handshake
    struct timespec timeout = { 
        .tv_sec = 1, 
        .tv_nsec = 0 
    };//create timer

    siginfo_t si;
    int sig = sigtimedwait(&mask, &si, &timeout);
    if (sig == SIGRTMIN+1) {
        printf("received SIGRTMIN+1 from server\n");
        fflush(stdout);
    } 
    else
        return 1;



    // 4) Open our end of the pipes
    pid_t client_pid = getpid();
    char fifo_c2s[64], fifo_s2c[64];
    snprintf(fifo_c2s, sizeof fifo_c2s, "FIFO_C2S_%d", client_pid);
    snprintf(fifo_s2c, sizeof fifo_s2c, "FIFO_S2C_%d", client_pid);

    FILE *WR = fopen(fifo_c2s, "w");
    if (!WR) {
        perror("fopen FIFO_C2S");
        return 1;
    }
    FILE *RD = fopen(fifo_s2c, "r");
    if (!RD) {
        perror("fopen FIFO_S2C");
        fclose(WR);
        return 1;
    }
    
    fprintf(WR, "%s", username);
    fflush(WR);




    // 6) Read back role and initial document snapshot:
    char response[256];
    //    - Read a line into `role` (e.g. "write\n" or "read\n")
    if (fgets(response, sizeof(response), RD) != NULL) {
        // Print the role as received (includes trailing newline)
        printf("Received role: %s", response);
        fflush(stdout);
    } else {
        fprintf(stderr, "cant to read role\n");
        return 1;
    }
    //    - Read version ("\n"-terminated integer)
    char version[32];
    if (fgets(version, sizeof(version), RD) == NULL) {
        fprintf(stderr, "Failed to read version from server\n");
        return 1;
    }
    printf("Received version: %s", version);
    fflush(stdout);

    //    - Read length ("\n"-terminated integer)
    char length[32];
    if (fgets(length, sizeof(length), RD) == NULL) {
        fprintf(stderr, "Failed to read document length\n");
        return 1;
    }
    printf("Received length: %s", length);
    fflush(stdout);

    size_t doc_length = (size_t)strtoull(length, NULL, 10);

    //    - Read that many bytes of document content

    char *document = malloc(doc_length + 1);
    if (!document) {
        perror("malloc");
        return 1;
    }
    size_t len_read = fread(document, 1, doc_length, RD);
    if (len_read != doc_length) {
        fprintf(stderr, "incorrect docuemtn length full document: expected %zu, got %zu\n", doc_length, len_read);
        free(document);
        return 1;
    }
    document[doc_length] = '\0';
    

    printf("Document content:\n%s", document);
    fflush(stdout);
    free(document);

    //    TODO: parse into your local `document` structure

    // 7) Enter the interactive loop:
    //    - On stdin: read a command line, validate length ≤256, write to fd_c2s
    //    - In another thread or via non-blocking read(fd_s2c): read each
    //      broadcasted VERSION…EDIT…END block and apply to your local doc,
    //      then maybe print updated lines or refresh the UI.

    pthread_t inp_th;
    if (pthread_create(&inp_th, NULL, input_thread_fn, WR) != 0) {
        perror("pthread_create input_thread");
        return EXIT_FAILURE;
    }
    // Spawn the “listener” thread
    pthread_t lst_th;
    if (pthread_create(&lst_th, NULL, listener_thread_fn, RD) != 0) {
        perror("pthread_create listener_thread");
        return EXIT_FAILURE;
    }

    // Wait for them to finish (they won’t, unless you exit on errors/disconnect)
    pthread_join(inp_th, NULL);
    pthread_join(lst_th, NULL);

    return EXIT_SUCCESS;
}

// Thread that reads from stdin and writes to the server FIFO
void *input_thread_fn(void *arg) {
    FILE *WR = arg;
    char buf[256]; // 256 + newline + '\0'
    while (fgets(buf, sizeof buf, stdin)) {
        size_t len = strlen(buf);
        if (len == 0 || buf[len-1] != '\n') {
            fprintf(stderr, "Commands must end with a newline and be ≤256 chars\n");
            // drain rest of line if too long...
            int c; while ((c = getchar()) != '\n' && c != EOF) ;
            continue;
        }
        // send to server
        if(len > 1){
           fputs(buf, WR);
            fflush(WR); 
        }

        if (strncmp(buf, "DISCONNECT", 10) == 0) {
            fclose(WR);
            break;
        }
        else if(strncmp(buf, "LOG?", 4) == 0){
            print_client_log(head, stdout);
            fflush(stdout);
            free_logs();
        }
    }
    return NULL;
}

// Thread that listens for broadcast blocks from the server
// void *listener_thread_fn(void *arg) {
//     FILE *RD = arg;
//     char line[512];
//     // Naïve state machine: read until “END\n” then apply block
//     while (fgets(line, sizeof line, RD)) {
//         fputs(line, stdout);
//         fflush(stdout);
//     }
//     fclose(RD);
//     return NULL;
// }

void *listener_thread_fn(void *arg) {
    FILE *RD = arg;
    char line[512];

    version_log *cur_bucket = NULL;
    char *saveptr;

    while (fgets(line, sizeof line, RD)) {
        // strip newline
        line[strcspn(line, "\n")] = '\0';

        if (strncmp(line, "VERSION ", 8) == 0) {
            uint64_t ver = strtoull(line + 8, NULL, 10);
            cur_bucket = new_version_bucket(ver);
        }
        else if (strncmp(line, "EDIT ", 5) == 0) {
        // line == "EDIT <user> <command…> SUCCESS\n"  or
        // line == "EDIT <user> <command…> REJECT <reason>\n"
        char *p = line + 5;           // skip over "EDIT "
        char *saveptr = NULL;

        // 1) pull off the username
        char *user = strtok_r(p, " ", &saveptr);
        if (!user) continue;

        // 2) `saveptr` now points at "<command…> SUCCESS" or "<command…> REJECT <reason>"
        char *rest = saveptr;

        // 3) detect SUCCESS vs REJECT, and split out the trailing status
        bool success = false;
        char *cmd_str = NULL;
        char *reason  = NULL;

        char *succ_pos = strstr(rest, " SUCCESS");
        if (succ_pos) {
            success = true;
            *succ_pos = '\0';        // terminate the command
            cmd_str   = rest;        // the full command
        } else {
            // must be a REJECT case
            char *rej_pos = strstr(rest, " REJECT ");
            if (!rej_pos) continue;  // malformed
            success = false;
            *rej_pos = '\0';               // terminate the command
            cmd_str  = rest;
            reason   = rej_pos + strlen(" REJECT ");
        }

        // 4) now `cmd_str` holds e.g. "INSERT 0 hello world"
        //    and `reason` (if non-NULL) holds e.g. "UNAUTHORISED"
        append_edit(cur_bucket, user, cmd_str, success, reason);
        }
        else if (strcmp(line, "END") == 0) {
            // bucket complete
            printf("reaached end\n");
            print_client_log(head, stdout);
        }
        
        // print_client_log(head, stdout);
    }

    fclose(RD);
    return NULL;
}

