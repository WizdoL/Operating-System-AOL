/*
 * ============================================================================
 * SIMULASI SISTEM TIME-SHARING
 * ============================================================================
 * Program ini mensimulasikan bagaimana sistem operasi mengelola multiple
 * proses menggunakan teknik time-sharing dengan signals dan timers.
 *
 * Konsep Time-Sharing:
 * - CPU time dibagi menjadi slot-slot waktu kecil (time quantum)
 * - Setiap proses mendapat giliran untuk berjalan selama 1 quantum
 * - Ketika quantum habis, proses di-preempt dan proses lain dijalankan
 * - Menggunakan algoritma Round-Robin scheduling
 *
 * Kompilasi: gcc -o time_sharing time_sharing_simulation.c -lrt
 * Jalankan:  ./time_sharing
 * ============================================================================
 */

#define _POSIX_C_SOURCE 199309L  // Untuk mengaktifkan fitur POSIX timer
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <sys/time.h>
#include <unistd.h>
#include <string.h>
#include <time.h>

/* ============================================================================
 * BAGIAN 1: DEFINISI KONSTANTA DAN STRUKTUR DATA
 * ============================================================================
 * Konstanta menentukan parameter sistem time-sharing:
 * - MAX_PROCESSES: Jumlah maksimum proses yang bisa dikelola
 * - TIME_QUANTUM_MS: Durasi setiap time slice dalam milidetik
 * - TOTAL_WORK: Jumlah "pekerjaan" yang harus diselesaikan tiap proses
 */

#define MAX_PROCESSES 5      // Maksimum 5 proses dalam sistem
#define TIME_QUANTUM_MS 500  // Time quantum = 500ms (0.5 detik)
#define TOTAL_WORK 10        // Setiap proses harus menyelesaikan 10 unit kerja

/*
 * Enum untuk status proses
 * Proses bisa dalam salah satu dari 4 state ini:
 */
typedef enum {
    READY,      // Proses siap dieksekusi, menunggu giliran CPU
    RUNNING,    // Proses sedang berjalan di CPU
    BLOCKED,    // Proses sedang menunggu I/O (tidak diimplementasikan di sini)
    TERMINATED  // Proses sudah selesai eksekusi
} ProcessState;

/*
 * Process Control Block (PCB)
 * Struktur data yang menyimpan informasi tentang setiap proses.
 * Dalam OS nyata, PCB menyimpan register, program counter, dll.
 */
typedef struct {
    int pid;                    // Process ID - identifikasi unik proses
    char name[20];              // Nama proses untuk display
    ProcessState state;         // Status proses saat ini
    int work_done;              // Jumlah pekerjaan yang sudah selesai
    int total_work;             // Total pekerjaan yang harus diselesaikan
    int time_slices_used;       // Berapa kali proses mendapat giliran CPU
    int priority;               // Prioritas proses (untuk pengembangan)
} PCB;

/* ============================================================================
 * BAGIAN 2: VARIABEL GLOBAL
 * ============================================================================
 * Variabel global diperlukan karena signal handler tidak bisa menerima
 * parameter tambahan. Dalam implementasi kernel nyata, ini akan berada
 * di struktur data kernel.
 */

PCB process_table[MAX_PROCESSES];  // Tabel semua proses (Process Table)
int num_processes = 0;              // Jumlah proses aktif dalam sistem
int current_process = -1;           // Index proses yang sedang berjalan
int context_switches = 0;           // Counter untuk menghitung context switch
int system_running = 1;             // Flag untuk menghentikan sistem

volatile sig_atomic_t timer_expired = 0;  // Flag dari signal handler
                                          // volatile: mencegah optimisasi compiler
                                          // sig_atomic_t: tipe aman untuk signal

/* ============================================================================
 * BAGIAN 3: FUNGSI UTILITAS
 * ============================================================================
 */

/*
 * Fungsi: get_state_string
 * Mengkonversi enum ProcessState ke string yang bisa dibaca manusia.
 * Berguna untuk menampilkan status proses di output.
 */
const char* get_state_string(ProcessState state) {
    switch(state) {
        case READY:      return "READY";      // Siap dieksekusi
        case RUNNING:    return "RUNNING";    // Sedang berjalan
        case BLOCKED:    return "BLOCKED";    // Menunggu I/O
        case TERMINATED: return "TERMINATED"; // Sudah selesai
        default:         return "UNKNOWN";
    }
}

/*
 * Fungsi: print_separator
 * Mencetak garis pemisah untuk memudahkan pembacaan output.
 */
void print_separator() {
    printf("\n");
    printf("══════════════════════════════════════════════════════════════\n");
}

/*
 * Fungsi: print_process_table
 * Menampilkan status semua proses dalam format tabel.
 * Ini seperti perintah 'ps' di Linux atau Task Manager di Windows.
 */
void print_process_table() {
    printf("\n┌─────────────────────────── PROCESS TABLE ───────────────────────────┐\n");
    printf("│ PID │    Name    │   State    │ Progress │ Time Slices │ Priority │\n");
    printf("├─────┼────────────┼────────────┼──────────┼─────────────┼──────────┤\n");

    for(int i = 0; i < num_processes; i++) {
        // Hitung progress dalam persen
        int progress = (process_table[i].work_done * 100) / process_table[i].total_work;

        // Tampilkan baris untuk setiap proses
        printf("│ %3d │ %-10s │ %-10s │   %3d%%   │     %3d     │    %2d    │\n",
               process_table[i].pid,
               process_table[i].name,
               get_state_string(process_table[i].state),
               progress,
               process_table[i].time_slices_used,
               process_table[i].priority);
    }
    printf("└─────────────────────────────────────────────────────────────────────┘\n");
}

/*
 * Fungsi: print_progress_bar
 * Menampilkan progress bar visual untuk proses yang sedang berjalan.
 * Membantu visualisasi kemajuan eksekusi proses.
 */
void print_progress_bar(int pid, int work_done, int total_work) {
    int bar_width = 30;  // Lebar progress bar dalam karakter
    int filled = (work_done * bar_width) / total_work;  // Bagian yang terisi

    printf("  Progress [");
    for(int i = 0; i < bar_width; i++) {
        if(i < filled) printf("█");      // Karakter filled
        else printf("░");                 // Karakter empty
    }
    printf("] %d/%d\n", work_done, total_work);
}

/* ============================================================================
 * BAGIAN 4: TIMER SIGNAL HANDLER
 * ============================================================================
 * Signal handler adalah fungsi yang dipanggil secara asinkron ketika
 * signal tertentu diterima. Dalam kasus ini, SIGALRM diterima ketika
 * timer habis (time quantum selesai).
 *
 * PENTING: Signal handler harus:
 * - Sangat singkat dan cepat
 * - Tidak memanggil fungsi yang tidak async-signal-safe
 * - Hanya mengubah variabel volatile sig_atomic_t
 */
void timer_handler(int signum) {
    /*
     * Parameter signum berisi nomor signal yang diterima.
     * SIGALRM = 14 pada kebanyakan sistem Unix/Linux.
     *
     * Kita hanya set flag, pemrosesan sebenarnya dilakukan di main loop.
     * Ini adalah praktik terbaik untuk signal handling.
     */
    (void)signum;  // Mencegah warning "unused parameter"
    timer_expired = 1;  // Set flag bahwa time quantum sudah habis
}

/* ============================================================================
 * BAGIAN 5: SETUP TIMER
 * ============================================================================
 * Fungsi ini mengkonfigurasi interval timer yang akan mengirim SIGALRM
 * secara periodik setiap TIME_QUANTUM_MS milidetik.
 */
void setup_timer() {
    /*
     * struct sigaction: Struktur untuk mengkonfigurasi signal handling
     * Lebih modern dan aman dibanding signal() yang sudah deprecated.
     */
    struct sigaction sa;

    // Isi struktur dengan nol untuk menghindari nilai sampah
    memset(&sa, 0, sizeof(sa));

    // Set handler function yang akan dipanggil saat signal diterima
    sa.sa_handler = timer_handler;

    // SA_RESTART: Jika system call terinterupsi, restart otomatis
    // Tanpa ini, read(), write() dll bisa gagal dengan EINTR
    sa.sa_flags = SA_RESTART;

    // Daftarkan handler untuk signal SIGALRM
    // SIGALRM adalah signal yang dikirim oleh alarm timer
    if(sigaction(SIGALRM, &sa, NULL) == -1) {
        perror("Error: Gagal setup signal handler");
        exit(1);
    }

    /*
     * struct itimerval: Struktur untuk mengkonfigurasi interval timer
     * - it_value: Waktu sampai timer pertama kali berbunyi
     * - it_interval: Interval untuk timer berikutnya (berulang)
     */
    struct itimerval timer;

    // Set interval timer (untuk pengulangan setelah timer pertama)
    timer.it_interval.tv_sec = 0;                           // 0 detik
    timer.it_interval.tv_usec = TIME_QUANTUM_MS * 1000;     // 500000 mikrodetik = 500ms

    // Set waktu untuk timer pertama
    timer.it_value.tv_sec = 0;
    timer.it_value.tv_usec = TIME_QUANTUM_MS * 1000;

    /*
     * setitimer(): Mengaktifkan timer
     * ITIMER_REAL: Timer berbasis wall-clock time (waktu nyata)
     *              Mengirim SIGALRM saat habis
     *
     * Alternatif lain:
     * - ITIMER_VIRTUAL: Hanya saat proses berjalan di user mode
     * - ITIMER_PROF: User mode + kernel mode
     */
    if(setitimer(ITIMER_REAL, &timer, NULL) == -1) {
        perror("Error: Gagal setup timer");
        exit(1);
    }

    printf("[TIMER] Timer dikonfigurasi dengan quantum = %d ms\n", TIME_QUANTUM_MS);
}

/*
 * Fungsi: stop_timer
 * Menghentikan timer dengan mengeset semua nilai ke 0.
 * Dipanggil saat semua proses sudah selesai.
 */
void stop_timer() {
    struct itimerval timer;
    memset(&timer, 0, sizeof(timer));  // Semua nilai = 0 berarti timer berhenti
    setitimer(ITIMER_REAL, &timer, NULL);
    printf("[TIMER] Timer dihentikan\n");
}

/* ============================================================================
 * BAGIAN 6: MANAJEMEN PROSES
 * ============================================================================
 */

/*
 * Fungsi: create_process
 * Membuat proses baru dan menambahkannya ke process table.
 * Dalam OS nyata, ini termasuk alokasi memori, setup stack, dll.
 */
void create_process(const char* name, int priority) {
    // Cek apakah masih ada slot untuk proses baru
    if(num_processes >= MAX_PROCESSES) {
        printf("[ERROR] Process table penuh! Maksimum %d proses.\n", MAX_PROCESSES);
        return;
    }

    // Inisialisasi PCB untuk proses baru
    PCB* new_process = &process_table[num_processes];

    new_process->pid = num_processes + 1;    // PID dimulai dari 1
    strncpy(new_process->name, name, 19);    // Copy nama dengan aman
    new_process->name[19] = '\0';            // Pastikan null-terminated
    new_process->state = READY;              // Proses baru dalam state READY
    new_process->work_done = 0;              // Belum ada pekerjaan selesai
    new_process->total_work = TOTAL_WORK;    // Total pekerjaan yang harus dilakukan
    new_process->time_slices_used = 0;       // Belum pernah dapat giliran CPU
    new_process->priority = priority;        // Set prioritas

    num_processes++;  // Increment counter proses

    printf("[KERNEL] Proses '%s' (PID=%d) dibuat dengan prioritas %d\n",
           name, new_process->pid, priority);
}

/*
 * Fungsi: get_next_process
 * Implementasi algoritma scheduling Round-Robin.
 * Mencari proses berikutnya yang dalam state READY untuk dieksekusi.
 *
 * Round-Robin: Setiap proses mendapat giliran secara berurutan.
 * Jika proses terakhir sudah dapat giliran, kembali ke proses pertama.
 */
int get_next_process() {
    // Jika belum ada proses yang berjalan, mulai dari 0
    int start = (current_process == -1) ? 0 : (current_process + 1) % num_processes;
    int checked = 0;  // Counter untuk mencegah infinite loop

    // Loop mencari proses yang READY
    while(checked < num_processes) {
        int idx = (start + checked) % num_processes;  // Index dengan wrapping

        // Cek apakah proses dalam state READY
        if(process_table[idx].state == READY) {
            return idx;  // Kembalikan index proses yang ditemukan
        }
        checked++;
    }

    return -1;  // Tidak ada proses READY (semua TERMINATED atau BLOCKED)
}

/*
 * Fungsi: context_switch
 * Melakukan context switch dari proses saat ini ke proses baru.
 *
 * Context Switch adalah operasi di mana CPU:
 * 1. Menyimpan state proses yang sedang berjalan (register, PC, dll)
 * 2. Memuat state proses baru dari PCB
 * 3. Mulai mengeksekusi proses baru
 *
 * Dalam simulasi ini, kita hanya mengubah status dan variabel.
 */
void context_switch(int new_process) {
    context_switches++;  // Increment counter context switch

    // Jika ada proses yang sedang berjalan, ubah statusnya ke READY
    if(current_process != -1 && process_table[current_process].state == RUNNING) {
        process_table[current_process].state = READY;
        printf("[SCHEDULER] Proses '%s' (PID=%d) di-preempt -> READY\n",
               process_table[current_process].name,
               process_table[current_process].pid);
    }

    // Set proses baru sebagai proses yang sedang berjalan
    current_process = new_process;
    process_table[current_process].state = RUNNING;
    process_table[current_process].time_slices_used++;

    print_separator();
    printf("[CONTEXT SWITCH #%d]\n", context_switches);
    printf("[SCHEDULER] Proses '%s' (PID=%d) sekarang RUNNING\n",
           process_table[current_process].name,
           process_table[current_process].pid);
}

/*
 * Fungsi: execute_current_process
 * Mensimulasikan eksekusi proses yang sedang berjalan.
 * Dalam OS nyata, CPU akan mengeksekusi instruksi proses.
 * Di sini kita mensimulasikan dengan menambah work_done.
 */
void execute_current_process() {
    if(current_process == -1) return;  // Tidak ada proses yang berjalan

    PCB* proc = &process_table[current_process];

    // Cek apakah proses masih dalam state RUNNING
    if(proc->state != RUNNING) return;

    // Simulasi pekerjaan: increment work_done
    // Dalam OS nyata, ini adalah eksekusi instruksi CPU
    proc->work_done++;

    printf("\n[CPU] Mengeksekusi '%s' (PID=%d)...\n", proc->name, proc->pid);
    print_progress_bar(proc->pid, proc->work_done, proc->total_work);

    // Cek apakah proses sudah menyelesaikan semua pekerjaan
    if(proc->work_done >= proc->total_work) {
        proc->state = TERMINATED;
        printf("[KERNEL] Proses '%s' (PID=%d) TERMINATED - Pekerjaan selesai!\n",
               proc->name, proc->pid);
    }
}

/*
 * Fungsi: all_processes_terminated
 * Mengecek apakah semua proses sudah selesai (TERMINATED).
 * Digunakan untuk menentukan kapan simulasi harus berhenti.
 */
int all_processes_terminated() {
    for(int i = 0; i < num_processes; i++) {
        // Jika ada proses yang belum TERMINATED, return false
        if(process_table[i].state != TERMINATED) {
            return 0;
        }
    }
    return 1;  // Semua proses sudah TERMINATED
}

/* ============================================================================
 * BAGIAN 7: SCHEDULER (MAIN LOOP)
 * ============================================================================
 * Scheduler adalah komponen inti dari sistem time-sharing.
 * Tugasnya adalah menentukan proses mana yang akan dieksekusi selanjutnya.
 */
void scheduler() {
    printf("\n");
    printf("╔══════════════════════════════════════════════════════════════════╗\n");
    printf("║           SCHEDULER MULAI - Round Robin Algorithm                ║\n");
    printf("║           Time Quantum: %d ms                                    ║\n", TIME_QUANTUM_MS);
    printf("╚══════════════════════════════════════════════════════════════════╝\n");

    // Pilih proses pertama untuk dieksekusi
    int next = get_next_process();
    if(next != -1) {
        context_switch(next);
    }

    /*
     * Main Scheduler Loop
     * Loop ini terus berjalan sampai semua proses selesai.
     * Setiap iterasi mewakili satu time quantum.
     */
    while(system_running && !all_processes_terminated()) {
        // Reset flag timer
        timer_expired = 0;

        // Eksekusi proses saat ini
        execute_current_process();

        // Tampilkan status semua proses
        print_process_table();

        /*
         * Tunggu sampai time quantum habis
         * pause() akan menunggu sampai signal diterima.
         * Ketika SIGALRM diterima, timer_handler() akan set timer_expired = 1
         */
        while(!timer_expired && !all_processes_terminated()) {
            pause();  // Tunggu signal
        }

        // Jika semua proses sudah selesai, keluar dari loop
        if(all_processes_terminated()) {
            break;
        }

        printf("\n[TIMER] ⏰ Time quantum habis! Interrupt diterima.\n");

        // Cari proses berikutnya untuk dieksekusi
        next = get_next_process();

        if(next != -1) {
            // Jika proses berikutnya berbeda, lakukan context switch
            if(next != current_process) {
                context_switch(next);
            } else {
                // Proses yang sama melanjutkan (tidak ada proses lain yang READY)
                printf("[SCHEDULER] Proses '%s' melanjutkan (tidak ada proses READY lain)\n",
                       process_table[current_process].name);
            }
        }
    }
}

/* ============================================================================
 * BAGIAN 8: FUNGSI UTILITAS TAMBAHAN
 * ============================================================================
 */

/*
 * Fungsi: print_statistics
 * Menampilkan statistik akhir setelah semua proses selesai.
 * Berguna untuk analisis performa sistem.
 */
void print_statistics() {
    print_separator();
    printf("\n");
    printf("╔══════════════════════════════════════════════════════════════════╗\n");
    printf("║                    STATISTIK SIMULASI                            ║\n");
    printf("╚══════════════════════════════════════════════════════════════════╝\n");
    printf("\n");
    printf("  Total Proses          : %d\n", num_processes);
    printf("  Total Context Switch  : %d\n", context_switches);
    printf("  Time Quantum          : %d ms\n", TIME_QUANTUM_MS);
    printf("\n");

    printf("  Detail per Proses:\n");
    printf("  ┌─────┬────────────┬─────────────┬──────────────────┐\n");
    printf("  │ PID │    Name    │ Time Slices │ Total CPU Time   │\n");
    printf("  ├─────┼────────────┼─────────────┼──────────────────┤\n");

    int total_slices = 0;
    for(int i = 0; i < num_processes; i++) {
        int cpu_time = process_table[i].time_slices_used * TIME_QUANTUM_MS;
        total_slices += process_table[i].time_slices_used;
        printf("  │ %3d │ %-10s │     %3d     │     %5d ms     │\n",
               process_table[i].pid,
               process_table[i].name,
               process_table[i].time_slices_used,
               cpu_time);
    }
    printf("  └─────┴────────────┴─────────────┴──────────────────┘\n");
    printf("\n");
    printf("  Total Time Slices     : %d\n", total_slices);
    printf("  Total Waktu Simulasi  : %d ms\n", total_slices * TIME_QUANTUM_MS);
    printf("\n");
}

/*
 * Fungsi: print_header
 * Menampilkan header program dengan informasi tentang simulasi.
 */
void print_header() {
    printf("\n");
    printf("╔══════════════════════════════════════════════════════════════════╗\n");
    printf("║                                                                  ║\n");
    printf("║           SIMULASI SISTEM TIME-SHARING                           ║\n");
    printf("║           Menggunakan Signals dan Timers                         ║\n");
    printf("║                                                                  ║\n");
    printf("║           Mata Kuliah: Operating System                          ║\n");
    printf("║                                                                  ║\n");
    printf("╠══════════════════════════════════════════════════════════════════╣\n");
    printf("║  Konsep yang Didemonstrasikan:                                   ║\n");
    printf("║  • Time-sharing dengan Round-Robin Scheduling                    ║\n");
    printf("║  • Preemptive Multitasking dengan Timer Interrupt                ║\n");
    printf("║  • Process Control Block (PCB) dan Process Table                 ║\n");
    printf("║  • Context Switching antar proses                                ║\n");
    printf("║  • Signal Handling untuk Timer Interrupt                         ║\n");
    printf("╚══════════════════════════════════════════════════════════════════╝\n");
    printf("\n");
}

/* ============================================================================
 * BAGIAN 9: MAIN FUNCTION
 * ============================================================================
 * Entry point program. Menginisialisasi sistem dan memulai simulasi.
 */
int main() {
    // Tampilkan header program
    print_header();

    printf("[INIT] Memulai inisialisasi sistem...\n\n");

    /*
     * Langkah 1: Buat beberapa proses simulasi
     * Setiap proses mewakili aplikasi berbeda yang berjalan bersamaan.
     * Parameter kedua adalah prioritas (untuk pengembangan lebih lanjut).
     */
    printf("[INIT] Membuat proses-proses simulasi...\n");
    create_process("Browser", 2);      // Simulasi web browser
    create_process("Editor", 1);       // Simulasi text editor
    create_process("Compiler", 3);     // Simulasi compiler
    create_process("Player", 2);       // Simulasi media player
    create_process("Terminal", 1);     // Simulasi terminal

    // Tampilkan status awal semua proses
    printf("\n[INIT] Status awal proses:\n");
    print_process_table();

    /*
     * Langkah 2: Setup timer untuk time quantum
     * Timer akan mengirim SIGALRM setiap TIME_QUANTUM_MS milidetik.
     */
    printf("\n[INIT] Mengkonfigurasi timer...\n");
    setup_timer();

    /*
     * Langkah 3: Mulai scheduler
     * Scheduler akan mengelola eksekusi semua proses.
     */
    printf("\n[INIT] Memulai scheduler...\n");
    scheduler();

    /*
     * Langkah 4: Cleanup setelah semua proses selesai
     */
    stop_timer();

    // Tampilkan status akhir dan statistik
    printf("\n[KERNEL] Semua proses telah selesai!\n");
    print_process_table();
    print_statistics();

    printf("\n[SYSTEM] Simulasi selesai. Terima kasih!\n\n");

    return 0;
}
