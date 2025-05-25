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
void *server_debug_loop(void *arg);

typedef struct client {
    pid_t                pid;
    FILE                *out;       // fdopen(fd_s2c, "w")
    struct client       *next;
    struct client       *prev;
} client;

static client *head_client; 

static document *doc;
static long interval;
static int clients;
static bool updated;

static void remove_client(client *c) {
    if (c->prev) c->prev->next = c->next;
    else         head_client       = c->next;
    if (c->next) c->next->prev = c->prev;

    free(c);
}

static client *find_client(pid_t pid) {
    for (client *c = head_client; c; c = c->next) {
        if (c->pid == pid) {
            
            return c;
        }
    }
    return NULL;
}

static void add_client(pid_t pid, FILE *out) {
    client *c = malloc(sizeof *c);
    if (!c) return;  // OOM?

    c->pid  = pid;
    c->out  = out;
    c->next = NULL;
    c->prev = NULL;

    // push onto head
    c->next = head_client;
    if (head_client) head_client->prev = c;
    head_client = c;
    
}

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
        if (n > 1 && username[n-1] == '\n') {
            username[n-1] = '\0';
        }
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

        FILE *out = fdopen(fd_s2c, "w");

        add_client(client_pid, out);

        fprintf(out, "%s\n", found_role); //send role
        // Send document version and contents
        fprintf(out, "%" PRIu64 "\n", doc->current_version);
        fprintf(out, "%" PRIu64 "\n", (uint64_t)doc->total_len);
        markdown_print(doc, out);
        fflush(out);
        // fclose(out);
         

        // 3) Loop reading commands from fd_c2s,
        // applying them to the document,
        // then return to waiting for more.
        char cmd[512];
        while (true) {
            ssize_t n = read(fd_c2s, cmd, sizeof cmd - 1);
            if (n <= 0) {
                // client closed their writer end (maybe crashed) → clean up
                break;
            }

            // ensure newline-terminated
            if (cmd[n-1] != '\n' || n > 256) {
                // Optionally queue a Reject here
                continue;
            }

            if(n > 1){
                cmd[n - 1] = '\0';
            }

            char *log_command = malloc(n);
            memcpy(log_command, cmd, n);
            // Check for DISCONNECT
            if (strcmp(cmd, "DISCONNECT") == 0) {
                // clean up this client's FIFOs & state, then break
                fprintf(stderr, "Client %s requested disconnect\n", username);
                client *to_remove = find_client(client_pid);
                remove_client(to_remove);
                clients--;
                free(log_command);
                break;
            }

            else if (strcmp(cmd, "LOG?") == 0){
                print_log(doc, out);
                fflush(out);
                free(log_command);
                continue;
            }
            else if(strcmp(cmd, "PERM?") == 0){
                fprintf(out, "%s\n", found_role);
                fflush(out);
                free(log_command);
                continue;
            }

            else if(strcmp(cmd, "DOC?") == 0){
                //char *text = markdown_flatten(doc);
                //fprintf(out, "%s\n", text);
                markdown_print(doc, out);
                fprintf(out, "\n");
                fflush(out);
                //free(text);
                free(log_command);
                continue;
            }
            else if(strcmp(found_role, "read") == 0){
                add_log(doc, username, log_command, false, "UNAUTHORISED");
                free(log_command);
                updated = true;
                continue;
            }
            else {
                char *saveptr = NULL;
                char *command = strtok_r(cmd, " ", &saveptr);
                char *pos_s;
                size_t pos;

                char *end_s; 
                size_t end;

                char *len_s;
                size_t len;

                char *level_s;
                size_t level;

                int success = 0;
                
                if (strcmp(command , "INSERT") == 0){
                    pos_s = strtok_r(NULL, " ", &saveptr);
                    pos = strtoull(pos_s, NULL, 10);

                    char *content = saveptr;

                    // pthread_mutex_lock(&doc->lock);
                    success = markdown_insert(doc, doc->current_version, pos, content);
                    // pthread_mutex_unlock(&doc->lock);

                }
                else if (strcmp(command , "DEL") == 0){
                    pos_s = strtok_r(NULL, " ", &saveptr);
                    pos = strtoull(pos_s, NULL, 10);

                    len_s = strtok_r(NULL, " ", &saveptr);
                    len = strtoull(len_s, NULL, 10);

                    // pthread_mutex_lock(&doc->lock);
                    success = markdown_delete(doc, doc->current_version, pos, len);
                    // pthread_mutex_unlock(&doc->lock);
                }
                else if (strcmp(command , "NEWLINE") == 0){
                    pos_s = strtok_r(NULL, " ", &saveptr);
                    pos = strtoull(pos_s, NULL, 10);

                    // pthread_mutex_lock(&doc->lock);
                    success = markdown_newline(doc, doc->current_version, pos);
                    // pthread_mutex_unlock(&doc->lock);
                }
                else if (strcmp(command , "HEADING") == 0){
                    level_s = strtok_r(NULL, " ", &saveptr);
                    level = strtoull(level_s, NULL, 10);

                    pos_s = strtok_r(NULL, " ", &saveptr);
                    pos = strtoull(pos_s, NULL, 10);

                    // pthread_mutex_lock(&doc->lock);
                    success = markdown_heading(doc, doc->current_version, level, pos);
                    // pthread_mutex_unlock(&doc->lock);
                }
                else if (strcmp(command , "BOLD") == 0){
                    pos_s = strtok_r(NULL, " ", &saveptr);
                    pos = strtoull(pos_s, NULL, 10);

                    end_s = strtok_r(NULL, " ", &saveptr);
                    end = strtoull(end_s, NULL, 10);

                    // pthread_mutex_lock(&doc->lock);
                    success = markdown_bold(doc, doc->current_version, pos, end);
                    // pthread_mutex_unlock(&doc->lock);
                }
                else if (strcmp(command , "ITALIC") == 0){
                    pos_s = strtok_r(NULL, " ", &saveptr);
                    pos = strtoull(pos_s, NULL, 10);

                    end_s = strtok_r(NULL, " ", &saveptr);
                    end = strtoull(end_s, NULL, 10);

                    // pthread_mutex_lock(&doc->lock);
                    success = markdown_italic(doc, doc->current_version, pos, end);
                    // pthread_mutex_unlock(&doc->lock);
                }
                else if (strcmp(command , "BLOCKQUOTE") == 0){
                    pos_s = strtok_r(NULL, " ", &saveptr);
                    pos = strtoull(pos_s, NULL, 10);

                    // pthread_mutex_lock(&doc->lock);
                    success = markdown_blockquote(doc, doc->current_version, pos);
                    // pthread_mutex_unlock(&doc->lock);
                }
                else if (strcmp(command , "ORDERED_LIST") == 0){
                    pos_s = strtok_r(NULL, " ", &saveptr);
                    pos = strtoull(pos_s, NULL, 10);

                    // pthread_mutex_lock(&doc->lock);
                    success = markdown_ordered_list(doc, doc->current_version, pos);
                    // pthread_mutex_unlock(&doc->lock);
                }
                else if (strcmp(command , "UNORDERED_LIST") == 0){
                    pos_s = strtok_r(NULL, " ", &saveptr);
                    pos = strtoull(pos_s, NULL, 10);

                    // pthread_mutex_lock(&doc->lock);
                    success = markdown_unordered_list(doc, doc->current_version, pos);
                    // pthread_mutex_unlock(&doc->lock);
                }
                else if (strcmp(command , "CODE") == 0){
                    pos_s = strtok_r(NULL, " ", &saveptr);
                    pos = strtoull(pos_s, NULL, 10);

                    end_s = strtok_r(NULL, " ", &saveptr);
                    end = strtoull(end_s, NULL, 10);

                    // pthread_mutex_lock(&doc->lock);
                    success = markdown_code(doc, doc->current_version, pos, end);
                    // pthread_mutex_unlock(&doc->lock);
                }
                else if (strcmp(command , "HORIZONTAL_RULE") == 0){
                    pos_s = strtok_r(NULL, " ", &saveptr);
                    pos = strtoull(pos_s, NULL, 10);

                    // pthread_mutex_lock(&doc->lock);
                    success = markdown_horizontal_rule(doc, doc->current_version, pos);
                    // pthread_mutex_unlock(&doc->lock);
                }
                else if (strcmp(command , "LINK") == 0){
                    pos_s = strtok_r(NULL, " ", &saveptr);
                    pos = strtoull(pos_s, NULL, 10);

                    end_s = strtok_r(NULL, " ", &saveptr);
                    end = strtoull(end_s, NULL, 10);

                    char *url = saveptr;

                    // pthread_mutex_lock(&doc->lock);
                    success = markdown_link(doc, doc->current_version, pos, end, url);
                    // pthread_mutex_unlock(&doc->lock);
                }

                bool suc = true;
                char *reason = " ";

                if(success != 0){
                    suc = false;
                    if(success == -1){
                        reason = "INVALID_CURSOR_POS";
                    }
                    if(success == -2){
                        reason = "DELETED_POS";
                    }
                }

                if(!updated){
                    updated = true;
                }

                add_log(doc, username, log_command, suc, reason);
                free(log_command);

            
            }


        }

        fclose(out);

    }
    //handle rejecting 
    else {
        clients--;
        dprintf(fd_s2c, "Reject UNAUTHORISED\n");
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
    free(found_role);
    return NULL;
}

void client_connect(pid_t client_pid) {
    clients++;
    pthread_t ptd;
    pid_t *arg = malloc(sizeof(pid_t)); 
    *arg = client_pid;

    // client *new_client = malloc(sizeof(client));
    // new_client->pid = client_pid;
    // new_client->out = NULL;

    // if(head_client == NULL){
    //     head_client = new_client;
    // }

    // else{
    //     client *cur = head_client;
    //     while(cur->next){
    //         cur = cur->next;
    //     }
    //     cur->next = new_client;
    //     new_client->prev = cur;
    // }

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
        if(updated){
            for (client *c = head_client; c; c = c->next) {
                FILE *out = c->out;
                print_pending(doc, out);
                fflush(out);
            }
            markdown_increment_version(doc);
            updated = false;
        }
        // NEED TO serialize and write EDIT/VERSION/END to all clients
    }
    return NULL;
}


int main(int argc, char **argv) {
    head_client = NULL;
    clients = 0;
    updated = false;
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

    pthread_t dbg_th;
    if (pthread_create(&dbg_th, NULL, server_debug_loop, NULL) != 0) {
        perror("pthread_create debug loop");
        exit(EXIT_FAILURE);
    }
    // Detach it—no need to join
    pthread_detach(dbg_th);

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
    }

    // shouldn't be reachable
    return EXIT_SUCCESS;
}


void *server_debug_loop(void *arg) {
    char line[128];

    while (fgets(line, sizeof(line), stdin)) {
        // strip newline
        line[strcspn(line, "\n")] = '\0';

        if (strcmp(line, "DOC?") == 0) {
            // pthread_mutex_lock(&doc->lock);
            markdown_print(doc, stdout);
            // pthread_mutex_unlock(&doc->lock);
            fflush(stdout);
        }
        else if (strcmp(line, "LOG?") == 0) {
            // pthread_mutex_lock(&doc->lock);
            print_log(doc, stdout);
            // pthread_mutex_unlock(&doc->lock);
            fflush(stdout);
        }
        else if (strcmp(line, "QUIT") == 0) {
            if (clients == 0) {
                FILE *out = fopen("doc.md", "w");
                if (!out) {
                    perror("fopen doc.md");
                } else {
                    // dump the document under lock
                    // pthread_mutex_lock(&doc->lock);
                    markdown_print(doc, out);
                    // pthread_mutex_unlock(&doc->lock);
                    fclose(out);
                    printf("Saved snapshot to doc.md\n");
                    fflush(stdout);
                }
                exit(0);
            } else {
                printf("QUIT rejected, %d clients still connected.\n", clients);
            }
        }
    }
    return NULL;
}