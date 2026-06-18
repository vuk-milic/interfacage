#include "lvgl.h"
#include <math.h> // Indispensable pour l'interpolation cosinusoïdale

// =========================================================
// BLOC ARDUINO (STM32) - CONFIGURATION ET ENREGISTREMENT
// =========================================================
#ifdef ARDUINO
#include <Arduino.h>
#include <AX12A.h>

HardwareSerial dxl_serial(PC7, PC6); 

// Tes 6 moteurs physiques
const uint8_t moteurs_id[6] = {0, 2, 3, 4, 5, 6};

// --- CONFIGURATION HAUTE PRÉCISION ---
#define RECORD_INTERVAL_MS 100 // Enregistre 10 fois par seconde
#define PLAY_INTERVAL_MS 20    // Rejoue à 50 FPS (Ultra fluide)
#define MAX_SAMPLES 300        // 300 points à 100ms = 30 secondes de mémoire

int positions_enregistrees[MAX_SAMPLES][6];
int vitesses_enregistrees[MAX_SAMPLES][6]; // NOUVEAU : Mémoire des vitesses
int total_points = 0;

enum ModeRobot { MODE_LIBRE, MODE_ENREGISTREMENT, MODE_LECTURE };
volatile ModeRobot mode_actuel = MODE_LIBRE;

int play_index = 0;
int interp_step = 0; 
unsigned long last_sample_time = 0;

// Structure pour renvoyer 2 valeurs d'un coup
struct DynamixelData {
    int position;
    int vitesse;
};

// --- FONCTION LECTURE (POSITION + VITESSE) AVEC ANTI-ÉCHO ---
DynamixelData lirePositionEtVitesse(uint8_t id) 
{
    DynamixelData data = {-1, 50}; // Valeurs par défaut en cas d'erreur
    while(dxl_serial.available()) dxl_serial.read(); 

    uint8_t length = 4;
    uint8_t instruction = 0x02; 
    uint8_t reg_start = 36;     // Registre 36 = Position actuelle
    uint8_t reg_len = 4;        // On demande 4 octets (Pos_L, Pos_H, Vit_L, Vit_H)
    uint8_t checksum = ~(id + length + instruction + reg_start + reg_len);

    uint8_t cmd[] = {0xFF, 0xFF, id, length, instruction, reg_start, reg_len, checksum};
    dxl_serial.write(cmd, sizeof(cmd));
    dxl_serial.flush(); 

    // 1. Aspiration de l'écho de ta résistance
    unsigned long start_time = millis();
    int echo_count = 0;
    while (echo_count < (int)sizeof(cmd)) {
        if (dxl_serial.available()) { dxl_serial.read(); echo_count++; }
        if (millis() - start_time > 50) return data; 
    }

    // 2. Lecture de la vraie réponse (10 octets attendus)
    uint8_t response[10];
    int response_count = 0;
    start_time = millis();
    while (response_count < 10) {
        if (dxl_serial.available()) { response[response_count] = dxl_serial.read(); response_count++; }
        if (millis() - start_time > 50) return data; 
    }

    if (response[0] != 0xFF || response[1] != 0xFF || response[2] != id) return data;

    // Décodage Position
    data.position = response[5] | (response[6] << 8);
    
    // Décodage Vitesse (Le bit 10 est le sens de rotation, on l'efface avec & 0x3FF)
    int raw_speed = response[7] | (response[8] << 8);
    data.vitesse = raw_speed & 0x3FF; 
    
    // Sécurité Dynamixel : La valeur 0 veut dire "Vitesse Maximale". 
    // Quand on est à l'arrêt, on force une vitesse très basse pour éviter les sauts.
    if(data.vitesse < 10) data.vitesse = 10;

    return data;
}
#endif

// --- OBJETS GRAPHIQUES ---
static lv_obj_t * label_status;

// --- GESTIONNAIRE DES BOUTONS DE L'ÉCRAN ---
static void btn_event_handler(lv_event_t * e)
{
    lv_event_code_t code = lv_event_get_code(e);
    int button_id = (int)(intptr_t)lv_event_get_user_data(e);

    if(code == LV_EVENT_CLICKED) {
        #ifdef ARDUINO
        char buf[64];

        if (button_id == 1) { // LANCER ENREGISTREMENT
            if (mode_actuel == MODE_LIBRE) {
                total_points = 0;
                for(int i = 0; i < 6; i++) { ax12a.torqueStatus(moteurs_id[i], false); delay(5); }
                mode_actuel = MODE_ENREGISTREMENT;
                last_sample_time = millis();
                lv_label_set_text(label_status, "Enregistrement en cours...");
            }
        }
        else if (button_id == 2) { // FINIR ENREGISTREMENT
            if (mode_actuel == MODE_ENREGISTREMENT) {
                mode_actuel = MODE_LIBRE;
                snprintf(buf, sizeof(buf), "Fini ! (%d points / %d sec)", total_points, total_points/10);
                lv_label_set_text(label_status, buf);
            }
        }
        else if (button_id == 3) { // JOUER
            if (mode_actuel == MODE_LIBRE && total_points > 0) {
                lv_label_set_text(label_status, "Activation force...");
                lv_timer_handler();

                for(int i = 0; i < 6; i++) { ax12a.torqueStatus(moteurs_id[i], true); delay(10); }
                
                play_index = 0;
                interp_step = 0; 
                mode_actuel = MODE_LECTURE;
                last_sample_time = millis();
                lv_label_set_text(label_status, "Lecture HD en cours...");
            }
        }
        else if (button_id == 4) { // RESET
            mode_actuel = MODE_LIBRE;
            total_points = 0;
            for(int i = 0; i < 6; i++) { ax12a.torqueStatus(moteurs_id[i], false); delay(5); }
            lv_label_set_text(label_status, "Memoire vide. Moteurs mous.");
        }
        #endif
    }
}

void testLvgl()
{
  lv_obj_set_flex_flow(lv_screen_active(), LV_FLEX_FLOW_COLUMN);
  lv_obj_set_flex_align(lv_screen_active(), LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

  label_status = lv_label_create(lv_screen_active());
  lv_label_set_text(label_status, "Moteurs mous. Pret.");
  lv_obj_set_style_margin_bottom(label_status, 15, 0);

  const char * btn_texts[4] = {
    "1. Lancer Enregistrement",
    "2. Finir Enregistrement",
    "3. JOUER FLUIDE (Mod 1)",
    "4. Reset / Rendre mou"
  };
  
  for(int i = 0; i < 4; i++) {
      lv_obj_t * btn = lv_button_create(lv_screen_active());
      lv_obj_set_size(btn, 240, 45);
      lv_obj_set_style_margin_top(btn, 8, 0);
      
      if(i == 2) lv_obj_set_style_bg_color(btn, lv_color_hex(0x00AA00), 0);
      if(i == 3) lv_obj_set_style_bg_color(btn, lv_color_hex(0xAA0000), 0);

      lv_obj_t * lbl = lv_label_create(btn);
      lv_label_set_text(lbl, btn_texts[i]);
      lv_obj_center(lbl);
      
      lv_obj_add_event_cb(btn, btn_event_handler, LV_EVENT_CLICKED, (void*)(intptr_t)(i + 1));
  }
}

// =========================================================
// CORPS PRINCIPAL DE LA BOUCLE RTOS (EXECUTION)
// =========================================================
#ifdef ARDUINO
#include "lvglDrivers.h"

void mySetup()
{
  testLvgl();
  ax12a.begin(115200, -1, &dxl_serial);
  delay(500);

  for(int i = 0; i < 6; i++) {
      ax12a.torqueStatus(moteurs_id[i], false);
      delay(5);
  }
}

void loop() {}

void myTask(void *pvParameters)
{
  TickType_t xLastWakeTime;
  xLastWakeTime = xTaskGetTickCount();
  while (1)
  {
    unsigned long now = millis();

    #ifdef ARDUINO
    // --- MODE 1 : ENREGISTREMENT ---
    if (mode_actuel == MODE_ENREGISTREMENT) {
        if (now - last_sample_time >= RECORD_INTERVAL_MS) { 
            last_sample_time = now;
            
            if (total_points < MAX_SAMPLES) {
                for(int i = 0; i < 6; i++) {
                    // On aspire la position ET la vitesse d'un coup !
                    DynamixelData data = lirePositionEtVitesse(moteurs_id[i]);
                    positions_enregistrees[total_points][i] = (data.position >= 0) ? data.position : 512;
                    vitesses_enregistrees[total_points][i]  = data.vitesse;
                }
                total_points++;
            } else {
                mode_actuel = MODE_LIBRE; 
            }
        }
    }
    
    // --- MODE 2 : LECTURE FLUIDE (COSINE INTERPOLATION) ---
    else if (mode_actuel == MODE_LECTURE) {
        
        if (now - last_sample_time >= PLAY_INTERVAL_MS) { 
            last_sample_time = now;
            
            if (play_index < total_points) {
                
                if (play_index == 0) {
                    // Au démarrage, on se place au point initial
                    for(int i = 0; i < 6; i++) {
                        ax12a.moveSpeed(moteurs_id[i], positions_enregistrees[0][i], 150);
                        vTaskDelay(pdMS_TO_TICKS(2));
                    }
                    interp_step = 0;
                    play_index++;
                } 
                else 
                {
                    interp_step++;
                    
                    int total_steps = RECORD_INTERVAL_MS / PLAY_INTERVAL_MS; // 100ms / 20ms = 5 étapes
                    float mu = (float)interp_step / (float)total_steps;
                    
                    // FORMULE COSINE : Permet des accélérations/décélérations ultra douces
                    float mu2 = (1.0 - cos(mu * 3.14159265)) / 2.0;

                    for(int i = 0; i < 6; i++) {
                        int pos_start = positions_enregistrees[play_index - 1][i];
                        int pos_end   = positions_enregistrees[play_index][i];
                        int vit_start = vitesses_enregistrees[play_index - 1][i];
                        int vit_end   = vitesses_enregistrees[play_index][i];
                        
                        // Application de la courbe sur la position ET la vitesse !
                        int pos_interp = pos_start * (1.0 - mu2) + pos_end * mu2;
                        int vit_interp = vit_start * (1.0 - mu2) + vit_end * mu2;

                        // Boost léger (+30) pour éviter que le moteur ne prenne du retard sur nos calculs
                        int vit_cible = constrain(vit_interp + 30, 20, 1023);

                        ax12a.moveSpeed(moteurs_id[i], pos_interp, vit_cible);
                        vTaskDelay(pdMS_TO_TICKS(1)); // Micro-pause pour protéger le bus électrique
                    }

                    if (interp_step >= total_steps) {
                        interp_step = 0;
                        play_index++;
                    }
                }
            } else {
                // FIN
                mode_actuel = MODE_LIBRE; 
                for(int i = 0; i < 6; i++) { ax12a.torqueStatus(moteurs_id[i], false); vTaskDelay(pdMS_TO_TICKS(5)); }
                lv_label_set_text(label_status, "Lecture terminee. Moteurs mous.");
            }
        }
    }
    #endif

    lv_timer_handler(); 
    vTaskDelayUntil(&xLastWakeTime, pdMS_TO_TICKS(10)); 
  }
}

// =========================================================
// SIMULATEUR PC
// =========================================================
#else
#include "app_hal.h"
#include <cstdio>

int main(void)
{
  lv_init();
  hal_setup();
  testLvgl();
  hal_loop();
  return 0;
}
#endif