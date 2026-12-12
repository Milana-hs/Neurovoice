// app/(tabs)/index.tsx
import React, { useState, useEffect, useRef } from 'react';
import { StyleSheet, Text, View, TouchableOpacity, ScrollView, StatusBar, Platform } from 'react-native';
import { ref, onValue } from 'firebase/database';
import * as Notifications from 'expo-notifications';
import { database } from '../../firebaseConfig';
import { registerForPushNotificationsAsync, sendPushNotification } from '../../notifications';

export default function TabOneScreen() {
  const [vitals, setVitals] = useState<{ heartRate: string | number; spo2: string | number }>({
    heartRate: '--',
    spo2: '--'
  });
  const [lastResponse, setLastResponse] = useState<string | null>(null);
  
  // FIX: Initialize with null and specify Subscription type
  const responseListener = useRef<Notifications.Subscription | null>(null);

  // ================= NOTIFICATION SETUP =================
  useEffect(() => {
    registerForPushNotificationsAsync();

    // Listener for notifications while app is open
    responseListener.current = Notifications.addNotificationReceivedListener(notification => {
      console.log("Notification Received:", notification);
    });

    return () => {
      // FIX: Check if current exists before removing
      if (responseListener.current) {
        Notifications.removeNotificationSubscription(responseListener.current);
      }
    };
  }, []);

  // ================= FIREBASE DATA LOGIC =================
  useEffect(() => {
    // 1. Listen for Vitals
    const vitalsRef = ref(database, 'vitals');
    const unsubscribeVitals = onValue(vitalsRef, (snapshot) => {
      const data = snapshot.val();
      if (data) {
        setVitals({
          heartRate: data.heartRate,
          spo2: data.spo2
        });
      }
    });

    // 2. Listen for Responses (Alert System)
    const responsesRef = ref(database, 'responses');
    const unsubscribeResponses = onValue(responsesRef, (snapshot) => {
      const data = snapshot.val();
      if (data) {
        Object.keys(data).forEach(async (key) => {
          if (data[key] === "yes") {
            const eventId = `${key}_yes`;
            if (lastResponse !== eventId) {
              setLastResponse(eventId);
              await sendPushNotification("NeuroVoice Alert 🚨", `Response: ${key.toUpperCase()} is YES!`);
            }
          }
        });
      }
    });

    return () => {
      unsubscribeVitals();
      unsubscribeResponses();
    };
  }, [lastResponse]);

  return (
    <View style={styles.container}>
      <StatusBar barStyle="dark-content" backgroundColor="#fff" />
      <ScrollView contentContainerStyle={styles.scrollContent}>
        
        {/* HEADER */}
        <View style={styles.header}>
          <Text style={styles.headerTitle}>Heart Health</Text>
        </View>

        {/* USER INFO */}
        <View style={styles.userInfoSection}>
          <Text style={styles.userName}>Hi, Jacobi</Text>
        </View>

        {/* MAIN HEALTH CARD */}
        <View style={styles.card}>
          <View style={styles.cardHeader}>
            <View style={styles.iconBox}>
              <Text style={styles.iconText}>❤️</Text>
            </View>
            <Text style={styles.cardTitle}>Health</Text>
          </View>
          <View style={styles.cardBody}>
            <Text style={styles.subText}>Last heart diagnosis</Text>
            <Text style={styles.highlightText}>27 days ago</Text>
          </View>
          <TouchableOpacity style={styles.diagnosticButton}>
            <Text style={styles.diagnosticText}>Diagnostic</Text>
          </TouchableOpacity>
        </View>

        {/* VITALS GRID */}
        <View style={styles.vitalsContainer}>
          
          {/* Heart Rate */}
          <View style={styles.vitalCard}>
            <View style={styles.vitalHeader}>
              <Text style={styles.vitalLabel}>Heart Rate</Text>
              <Text style={styles.vitalUnit}>bpm</Text>
            </View>
            <Text style={styles.vitalValue}>{vitals.heartRate}</Text>
            <View style={styles.vitalFooter}>
               <Text style={styles.vitalStatus}>Normal</Text>
            </View>
          </View>

          {/* SpO2 */}
          <View style={styles.vitalCard}>
            <View style={styles.vitalHeader}>
              <Text style={styles.vitalLabel}>SpO2</Text>
              <Text style={styles.vitalUnit}>%</Text>
            </View>
            <Text style={styles.vitalValue}>{vitals.spo2}</Text>
            <View style={styles.vitalFooter}>
               <Text style={styles.vitalStatus}>Good</Text>
            </View>
          </View>

        </View>

        {/* DOCTOR SECTION */}
        <View style={styles.doctorSection}>
          <View style={styles.doctorInfo}>
            <View style={styles.doctorAvatar}>
              <Text style={styles.avatarText}>RF</Text>
            </View>
            <View>
              <Text style={styles.doctorName}>Robert Fox</Text>
              <Text style={styles.doctorRole}>Heart Specialist</Text>
            </View>
          </View>
          <TouchableOpacity>
            <Text style={styles.messageIcon}>✉️</Text>
          </TouchableOpacity>
        </View>

      </ScrollView>
    </View>
  );
}

const styles = StyleSheet.create({
  container: {
    flex: 1,
    backgroundColor: '#FFFFFF',
  },
  scrollContent: {
    padding: 20,
    paddingBottom: 100, 
  },
  header: {
    marginTop: 10,
    marginBottom: 10,
  },
  headerTitle: {
    fontSize: 28,
    fontWeight: 'bold',
    color: '#1F2937',
  },
  userInfoSection: {
    marginBottom: 20,
  },
  userName: {
    fontSize: 20,
    color: '#4B5563',
    fontWeight: '500',
  },
  card: {
    backgroundColor: '#F3F4F6',
    borderRadius: 20,
    padding: 20,
    marginBottom: 20,
    shadowColor: "#000",
    shadowOffset: { width: 0, height: 2 },
    shadowOpacity: 0.05,
    shadowRadius: 3.84,
    elevation: 5,
  },
  cardHeader: {
    flexDirection: 'row',
    alignItems: 'center',
    marginBottom: 15,
  },
  iconBox: {
    width: 40,
    height: 40,
    borderRadius: 20,
    backgroundColor: '#FFE4E6',
    justifyContent: 'center',
    alignItems: 'center',
    marginRight: 10,
  },
  iconText: {
    fontSize: 20,
  },
  cardTitle: {
    fontSize: 18,
    fontWeight: 'bold',
    color: '#111827',
  },
  cardBody: {
    marginBottom: 15,
  },
  subText: {
    fontSize: 14,
    color: '#6B7280',
  },
  highlightText: {
    fontSize: 18,
    fontWeight: 'bold',
    color: '#111827',
    marginTop: 5,
  },
  diagnosticButton: {
    backgroundColor: '#FFFFFF',
    paddingVertical: 12,
    borderRadius: 12,
    alignItems: 'center',
    shadowColor: "#000",
    shadowOffset: { width: 0, height: 1 },
    shadowOpacity: 0.1,
    shadowRadius: 2,
    elevation: 2,
  },
  diagnosticText: {
    color: '#BE123C',
    fontWeight: 'bold',
    fontSize: 16,
  },
  vitalsContainer: {
    flexDirection: 'row',
    justifyContent: 'space-between',
    marginBottom: 25,
  },
  vitalCard: {
    width: '48%',
    backgroundColor: '#F9FAFB',
    borderRadius: 20,
    padding: 15,
    borderWidth: 1,
    borderColor: '#E5E7EB',
  },
  vitalHeader: {
    flexDirection: 'row',
    justifyContent: 'space-between',
    alignItems: 'center',
    marginBottom: 10,
  },
  vitalLabel: {
    fontSize: 14,
    color: '#6B7280',
    fontWeight: '600',
  },
  vitalUnit: {
    fontSize: 12,
    color: '#9CA3AF',
    backgroundColor: '#E5E7EB',
    paddingHorizontal: 6,
    paddingVertical: 2,
    borderRadius: 4,
  },
  vitalValue: {
    fontSize: 28,
    fontWeight: 'bold',
    color: '#111827',
  },
  vitalFooter: {
    marginTop: 5,
  },
  vitalStatus: {
    fontSize: 12,
    color: '#10B981',
    fontWeight: '600',
  },
  doctorSection: {
    flexDirection: 'row',
    justifyContent: 'space-between',
    alignItems: 'center',
    padding: 15,
    backgroundColor: '#FFFFFF',
    borderRadius: 15,
    borderWidth: 1,
    borderColor: '#F3F4F6',
  },
  doctorInfo: {
    flexDirection: 'row',
    alignItems: 'center',
  },
  doctorAvatar: {
    width: 50,
    height: 50,
    borderRadius: 25,
    backgroundColor: '#DBEAFE',
    justifyContent: 'center',
    alignItems: 'center',
    marginRight: 15,
  },
  avatarText: {
    color: '#1E40AF',
    fontWeight: 'bold',
    fontSize: 16,
  },
  doctorName: {
    fontSize: 16,
    fontWeight: 'bold',
    color: '#1F2937',
  },
  doctorRole: {
    fontSize: 12,
    color: '#6B7280',
  },
  messageIcon: {
    fontSize: 24,
  }
});