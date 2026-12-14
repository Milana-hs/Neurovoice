// firebaseConfig.ts
import { initializeApp, FirebaseApp } from "firebase/app";
import { getDatabase, Database } from "firebase/database";

// Your web app's Firebase configuration
const firebaseConfig = {
  databaseURL: "https://nerovoice-c28cb-default-rtdb.asia-southeast1.firebasedatabase.app"
};

// Initialize Firebase with types
const app: FirebaseApp = initializeApp(firebaseConfig);
const database: Database = getDatabase(app);

export { app, database };