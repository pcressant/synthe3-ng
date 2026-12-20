# Journal des versions

Le numéro de version est écrit dans le seul fichier `VERSION`. La section
correspondante de ce journal sert de notes à la publication GitHub.

## [0.6.2] - 2026-12-20

### Documentation
- Le manifeste de l'extension NVDA est bilingue : résumé et description en
  français et en anglais, pour la fiche de l'Add-on Store et le public
  international.
- La provenance du moteur est désormais bilingue : `UPSTREAM.md` en anglais
  et `UPSTREAM.fr.md` en français (ancien `UPSTREAM.md` renommé). Les deux
  fichiers sont embarqués dans le paquet NVDA et installés avec la
  documentation.

## [0.6.1] - 2026-12-16

### Corrections
- Un texte dont la lecture dépasserait 400 secondes (par exemple une longue
  suite de « ¿ » à la vitesse la plus lente) n'est plus perdu en entier : la
  lecture s'arrête à 400 secondes et la suite de l'énoncé est lue normalement.
  Avant, NVDA abandonnait tout le reste de l'énoncé et Orca arrêtait le message.
- Spiel : les positions des mots et des phrases restent justes après une
  instruction `<?…?>` contenant un guillemet ; elles étaient décalées et
  pouvaient dépasser la fin du texte.

### Tests
- Fuzzing guidé par la couverture (libFuzzer, AddressSanitizer, UBSan) du
  texte, du moteur, du module Speech Dispatcher, du chemin complet de NVDA et
  de Spiel : `make fuzz`. Les deux corrections ci-dessus en sont issues.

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
