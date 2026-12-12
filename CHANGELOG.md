# Journal des versions

Le numéro de version est écrit dans le seul fichier `VERSION`. La section
correspondante de ce journal sert de notes à la publication GitHub.

## [0.6.0] - 2026-12-12

### Ajouts
- Fournisseur Spiel pour GNOME (`synthe3-ng-spiel`, service D-Bus
  `org.synthe3ng.Speech.Provider`) : voix Michel, événements de mot, de phrase
  et marques SSML, débit et hauteur. Voir `docs/spiel.md`.

### Changements
- Analyse SSML et calibrage débit/hauteur partagés par Speech Dispatcher,
  Spiel et NVDA. L'API C passe en ABI 3 (`s3_api_levels`) : une DLL ABI 2 est
  refusée par l'extension NVDA.

### Corrections
- NVDA ne lit plus « moins » pour un tiret conservé collé devant un chiffre
  (par exemple « toto-2.4 »).
- Speech Dispatcher : la pause ne synthétise plus le texte jusqu'à la marque
  suivante ; l'arrêt après pause est immédiat.
- Retrait des balises SSML plus robuste (attributs entre guillemets, `<` qui
  n'ouvre pas de balise).
- Épellation : les séparateurs restent corrects entre plusieurs morceaux de texte.
- NVDA : arrêt et pause plus sûrs pendant la lecture et à la fermeture.

## [0.5.0] - 2026-10-28

- Extension NVDA minimale pour NVDA 2026.2 (Windows x64), avec liens vers les
  sources GitHub.
- Voyelles isolées accentuées nommées (« e accent aigu »).
- API C annulable et DLL Windows x64.

## [0.3.0] - 2026-10-25

- Réécriture en C11 du moteur Synthé3, module Speech Dispatcher et voix Michel.
